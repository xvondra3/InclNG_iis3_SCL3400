/*
 * bt_st.h – společné funkce pro ST senzory (IIS2ICLX, IIS3DWB)
 * SPI mode 3, 4-wire, bit7 adresy = READ, auto-increment (IF_INC=1)
 */
#ifndef BT_ST_H
#define BT_ST_H

#include "bt_common.h"

#define ST_FIFO_CTRL1    0x07      /* R/W 8 bit, default 0x00 – vhodný pro test zápisu */
#define ST_COUNTER_BDR1  0x0B
#define ST_INT1_CTRL     0x0D
#define ST_INT2_CTRL     0x0E
#define ST_WHO_AM_I      0x0F
#define ST_CTRL1_XL      0x10
#define ST_CTRL3_C       0x12      /* default 0x04, bit0 = SW_RESET, bit6 = BDU */
#define ST_CTRL4_C       0x13      /* bit2 = I2C_disable */
#define ST_CTRL5_C       0x14      /* bit1:0 = ST1_XL:ST0_XL */
#define ST_STATUS_REG    0x1E      /* bit0 = XLDA */
#define ST_OUTX_L_A      0x28

static int     st_cs      = -1;    /* CS testovaného senzoru */
static uint8_t st_who_exp = 0;     /* očekávaná hodnota WHO_AM_I */

static uint8_t st_read(uint8_t reg)
{
    uint8_t tx[2] = { (uint8_t)(reg | 0x80), 0 }, rx[2] = { 0, 0 };
    bt_xfer(st_cs, tx, rx, 2);
    return rx[1];
}

static void st_write(uint8_t reg, uint8_t val)
{
    uint8_t tx[2] = { (uint8_t)(reg & 0x7F), val }, rx[2];
    bt_xfer(st_cs, tx, rx, 2);
}

static void st_burst(uint8_t reg, uint8_t *buf, int n)      /* n <= 15 */
{
    uint8_t tx[16] = { 0 }, rx[16] = { 0 };
    tx[0] = (uint8_t)(reg | 0x80);
    bt_xfer(st_cs, tx, rx, n + 1);
    memcpy(buf, rx + 1, (size_t)n);
}

/* SW reset; 0 = OK, -1 = bit SW_RESET se nevynuloval */
static int st_reset(void)
{
    st_write(ST_CTRL3_C, 0x01);
    for (int i = 0; i < 100; i++) {
        gpioDelay(1000);
        if (!(st_read(ST_CTRL3_C) & 0x01)) { gpioDelay(20000); return 0; }
    }
    gpioDelay(20000);
    return -1;
}

/* ---------- statistika z n vzorků (16-bit, little endian od OUTX_L_A) ---------- */
typedef struct {
    double mean[3];     /* LSB */
    double sd[3];       /* LSB */
    int    minv[3], maxv[3];
} st_stats_t;

/* Čeká na XLDA, čte n_axes os. Vrací 0 = OK, -1 = XLDA se nenastavil (timeout). */
static int st_collect(int n_axes, int n, int discard, st_stats_t *s)
{
    double sum[3] = { 0, 0, 0 }, sq[3] = { 0, 0, 0 };
    memset(s, 0, sizeof *s);
    for (int a = 0; a < 3; a++) { s->minv[a] = 32767; s->maxv[a] = -32768; }

    for (int k = 0; k < n + discard; k++) {
        int t;
        for (t = 0; t < 400; t++) {
            if (st_read(ST_STATUS_REG) & 0x01) break;
            gpioDelay(500);
        }
        if (t == 400) return -1;

        uint8_t b[6];
        st_burst(ST_OUTX_L_A, b, 2 * n_axes);
        if (k < discard) continue;

        for (int a = 0; a < n_axes; a++) {
            int raw = (int16_t)(b[2 * a] | (b[2 * a + 1] << 8));
            sum[a] += raw;
            sq[a]  += (double)raw * raw;
            if (raw < s->minv[a]) s->minv[a] = raw;
            if (raw > s->maxv[a]) s->maxv[a] = raw;
        }
    }
    for (int a = 0; a < n_axes; a++) {
        s->mean[a] = sum[a] / n;
        double var = sq[a] / n - s->mean[a] * s->mean[a];
        s->sd[a]   = sqrt(var > 0 ? var : 0);
    }
    return 0;
}

/* ---------- společné testy ---------- */

static void st_bus_hint(int v, uint8_t got, uint8_t exp)
{
    if (!v) return;
    if (got == 0x00)
        printf("   Tip: čteno 0x00 -> MISO (SDO) je pořád v log.0: senzor neodpovídá.\n"
               "        Zkontroluj napájení VDD/VDD_IO, pájení CS, SCK(SPC), SDI, SDO,\n"
               "        zkrat SDO na GND, správné GPIO pro CS.\n");
    else if (got == 0xFF)
        printf("   Tip: čteno 0xFF -> MISO je v log.1 nebo plave: senzor nenapájen,\n"
               "        nezapájený CS/SDO/SCK, CS nedorazil k senzoru nebo zkrat SDO na VDD.\n");
    else
        printf("   Tip: odlišné bity (XOR) = 0x%02X -> zkontroluj SCK, SDI, SDO, "
               "studené spoje,\n        přeslechy, příliš dlouhé vodiče (zkus snížit SPI_HZ).\n",
               got ^ exp);
}

static int st_test_whoami(int v)
{
    int bad = 0;
    uint8_t first = 0, last = 0;
    for (int i = 0; i < 20; i++) {
        last = st_read(ST_WHO_AM_I);
        if (i == 0) first = last;
        if (last != st_who_exp) bad++;
        gpioDelay(200);
    }
    if (bad == 0) {
        VP("  WHO_AM_I = 0x%02X (očekáváno 0x%02X), 20x přečteno shodně\n", first, st_who_exp);
        return 0;
    }
    VP("  WHO_AM_I: očekáváno 0x%02X, první čtení 0x%02X, poslední 0x%02X, "
       "špatně %d z 20\n", st_who_exp, first, last, bad);
    if (bad < 20) VP("   Tip: občasná chyba -> studený spoj / špatný kontakt.\n");
    st_bus_hint(v, last, st_who_exp);
    return 1;
}

static int st_test_regrw(int v)
{
    static const uint8_t pat[] = { 0xAA, 0x55, 0xF0, 0x0F, 0x01, 0x02, 0x04, 0x08,
                                   0x10, 0x20, 0x40, 0x80, 0xFF, 0x00 };
    int bad = 0;
    for (unsigned i = 0; i < sizeof pat; i++) {
        st_write(ST_FIFO_CTRL1, pat[i]);
        uint8_t r = st_read(ST_FIFO_CTRL1);
        if (r != pat[i]) {
            VP("  FIFO_CTRL1: zapsáno 0x%02X, přečteno 0x%02X (XOR 0x%02X)\n",
               pat[i], r, pat[i] ^ r);
            bad++;
        }
    }
    st_write(ST_FIFO_CTRL1, 0x00);
    if (bad == 0) VP("  zápis/čtení %u vzorů do FIFO_CTRL1 (0x07) v pořádku\n", (unsigned)sizeof pat);
    else VP("   Tip: čtení WHO_AM_I prošlo, ale zápis ne -> zkontroluj pájení SDI (MOSI)\n"
            "        a SCK; nebo se zapisuje do jiného senzoru (špatné CS).\n");
    return bad ? 1 : 0;
}

static int st_test_reset(int v)
{
    int err = 0;
    if (st_reset() < 0) {
        VP("  SW_RESET bit se nevynuloval do 100 ms\n");
        err = 1;
    }
    uint8_t c3 = st_read(ST_CTRL3_C);
    uint8_t f1 = st_read(ST_FIFO_CTRL1);
    VP("  po resetu: CTRL3_C = 0x%02X (očekáváno 0x04), FIFO_CTRL1 = 0x%02X (očekáváno 0x00)\n", c3, f1);
    if (c3 != 0x04 || f1 != 0x00) err = 1;
    return err;
}

#endif
