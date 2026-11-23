/*
 * test_iis3dwb.c – test osazení/zapájení senzoru IIS3DWB (SPI mode 3, INT1, INT2)
 *
 * Testy: WHO_AM_I (0x7B) -> zápis/čtení registru -> reset -> data XYZ -> self-test
 *        -> INT1/INT2 (úrovně, přeslech, frekvence DRDY pulzů ~26.7 kHz)
 * Při chybě vypíše příčinu a opakuje selhaný test ve smyčce (Ctrl+C = konec).
 *
 * Build: gcc -O2 -Wall -o test_iis3dwb test_iis3dwb.c -lpigpio -lrt -lpthread -lm
 * Run  : sudo ./test_iis3dwb
 */
#include "bt_st.h"

#define LSB_G_2G   0.000061        /* ±2 g: 0.061 mg/LSB */
#define LSB_G_8G   0.000244        /* ±8 g: 0.244 mg/LSB */

/* CTRL1_XL: XL_EN=101 (bity 7:5), FS bity 3:2 (00=±2g, 10=±4g, 11=±8g, 01=±16g) */
#define CTRL1_2G   0xA0
#define CTRL1_8G   0xAC

static void dev_init(uint8_t ctrl1_xl)
{
    st_reset();
    st_write(ST_CTRL4_C, 0x04);     /* I2C_disable = 1 */
    st_write(ST_CTRL3_C, 0x44);     /* BDU = 1, IF_INC = 1 */
    st_write(ST_CTRL1_XL, ctrl1_xl);
}

static int test_data(int v)
{
    st_stats_t s;
    int err = 0;

    dev_init(CTRL1_2G);
    gpioDelay(50000);
    if (st_collect(3, 200, 20, &s) < 0) {
        VP("  CHYBA: XLDA (data ready) se nenastavil -> senzor negeneruje data\n"
           "   Tip: napájení VDD/VDD_IO, studený spoj, chybná konfigurace po resetu.\n");
        return 1;
    }
    const char *ax[3] = { "X", "Y", "Z" };
    double m[3];
    for (int a = 0; a < 3; a++) {
        m[a] = s.mean[a] * LSB_G_2G;
        VP("  osa %s: průměr %+.4f g, p-p %d LSB, sd %.2f LSB (%.2f mg)\n", ax[a], m[a],
           s.maxv[a] - s.minv[a], s.sd[a], s.sd[a] * LSB_G_2G * 1000);
        if (s.maxv[a] == s.minv[a]) {
            VP("   CHYBA: osa %s je zamrzlá (žádný šum) -> data nejsou čtena správně\n", ax[a]);
            err = 1;
        }
        if (fabs(m[a]) > 1.4) {
            VP("   CHYBA: osa %s mimo reálný rozsah (>1.4 g)\n", ax[a]);
            err = 1;
        }
        if (s.sd[a] * LSB_G_2G > 0.1)
            VP("   VAROVÁNÍ: velký šum osy %s – vibrace / hýbe se deska?\n", ax[a]);
    }
    double mag = sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    VP("  |a| = %.4f g (očekáváno ~1 g, tolerance zero-g offsetu je ±180 mg/osu)\n", mag);
    if (mag < 0.6 || mag > 1.4) {
        VP("   CHYBA: velikost zrychlení neodpovídá 1 g\n");
        err = 1;
    }
    return err;
}

static int test_selftest(int v)
{
    st_stats_t off, on;
    int err = 0;

    dev_init(CTRL1_8G);             /* self-test se má dělat při FS >= 4 g */
    gpioDelay(50000);
    if (st_collect(3, 100, 20, &off) < 0) { VP("  CHYBA: žádná data (XLDA)\n"); return 1; }

    st_write(ST_CTRL5_C, 0x01);     /* ST0_XL = 1: kladný self-test */
    gpioDelay(100000);
    int r = st_collect(3, 100, 20, &on);
    st_write(ST_CTRL5_C, 0x00);
    if (r < 0) { VP("  CHYBA: žádná data (XLDA) při self-testu\n"); return 1; }

    const char *ax[3] = { "X", "Y", "Z" };
    for (int a = 0; a < 3; a++) {
        double d = fabs(on.mean[a] - off.mean[a]) * LSB_G_8G * 1000.0;   /* mg */
        VP("  osa %s: změna při self-testu %.0f mg (datasheet: 800 .. 3200 mg)\n", ax[a], d);
        if (d < 800.0 || d > 3200.0) err = 1;
    }
    if (err) VP("   Tip: self-test mimo limity -> poškozený MEMS element (přehřátí při pájení,\n"
                "        mechanické poškození), nebo vadný čip.\n");
    return err;
}

/* ---------------------------- INT1 / INT2 ---------------------------- */

/* Přečte úroveň pinu; podle očekávané hodnoty zapne na RPi pull-down (čekáme 1)
 * nebo pull-up (čekáme 0). Tím se odhalí i nezapájený/přerušený pin:
 * plovoucí vstup by se nechal "utáhnout" na opačnou úroveň, než se očekává. */
static int int_level(int pin, int expect)
{
    gpioSetMode(pin, PI_INPUT);
    gpioSetPullUpDown(pin, expect ? PI_PUD_DOWN : PI_PUD_UP);
    gpioDelay(300);
    return gpioRead(pin);
}

static void int_pins_restore(void)    /* výchozí stav GPIO: pull-down (INT1 nesmí být při power-up v 1) */
{
    gpioSetPullUpDown(PIN_IIS3DWB_INT1, PI_PUD_DOWN);
    gpioSetPullUpDown(PIN_IIS3DWB_INT2, PI_PUD_DOWN);
}

static int check_level(int v, const char *name, int got, int exp)
{
    if (got == exp) { VP("  %s = %d  OK\n", name, got); return 0; }
    VP("  %s = %d, očekáváno %d  <-- CHYBA\n", name, got, exp);
    return 1;
}

static int test_int(int v)
{
    int err = 0;

    dev_init(CTRL1_2G);
    st_write(ST_INT1_CTRL, 0x00);
    st_write(ST_INT2_CTRL, 0x00);
    st_write(ST_COUNTER_BDR1, 0x00);
    gpioDelay(30000);

    /* A) bez routingu DRDY musí být oba piny v log.0 */
    VP("  A) DRDY nevyvedeno na piny:\n");
    int a1 = check_level(v, "INT1", int_level(PIN_IIS3DWB_INT1, 0), 0);
    int a2 = check_level(v, "INT2", int_level(PIN_IIS3DWB_INT2, 0), 0);
    if (a1) VP("   Tip INT1: zůstává v 1 -> pin není zapájený/propojený s RPi, nebo zkrat na 3V3.\n");
    if (a2) VP("   Tip INT2: zůstává v 1 -> pin není zapájený/propojený s RPi, nebo zkrat na 3V3.\n");

    /* B) jen INT1 = DRDY (latched) -> INT1 = 1, INT2 = 0 */
    st_write(ST_INT1_CTRL, 0x01);        /* INT1_DRDY_XL */
    gpioDelay(2000);
    VP("  B) DRDY pouze na INT1:\n");
    int b1 = check_level(v, "INT1", int_level(PIN_IIS3DWB_INT1, 1), 1);
    int b2 = check_level(v, "INT2", int_level(PIN_IIS3DWB_INT2, 0), 0);
    if (b1) VP("   Tip INT1: nedosáhl log.1 -> nezapájený pin 4 (INT1), přerušený spoj nebo zkrat na GND.\n");
    if (b2) VP("   Tip: INT2 reaguje na INT1 -> zkrat mezi INT1 a INT2.\n");

    /* C) jen INT2 = DRDY -> INT1 = 0, INT2 = 1 */
    st_write(ST_INT1_CTRL, 0x00);
    st_write(ST_INT2_CTRL, 0x01);        /* INT2_DRDY_XL */
    gpioDelay(2000);
    VP("  C) DRDY pouze na INT2:\n");
    int c1 = check_level(v, "INT1", int_level(PIN_IIS3DWB_INT1, 0), 0);
    int c2 = check_level(v, "INT2", int_level(PIN_IIS3DWB_INT2, 1), 1);
    if (c2) VP("   Tip INT2: nedosáhl log.1 -> nezapájený pin 9 (INT2), přerušený spoj nebo zkrat na GND.\n");
    if (c1) VP("   Tip: INT1 reaguje na INT2 -> zkrat mezi INT1 a INT2.\n");

    err = a1 | a2 | b1 | b2 | c1 | c2;

    /* D) pulzní DRDY (18.75 us) na obou pinech, změří se frekvence (~26.667 kHz) */
    st_write(ST_COUNTER_BDR1, 0x80);     /* dataready_pulsed */
    st_write(ST_INT1_CTRL, 0x01);
    st_write(ST_INT2_CTRL, 0x01);
    gpioSetPullUpDown(PIN_IIS3DWB_INT1, PI_PUD_OFF);
    gpioSetPullUpDown(PIN_IIS3DWB_INT2, PI_PUD_OFF);
    gpioDelay(2000);

    double best1 = 0, best2 = 0;
    for (int rep = 0; rep < 3; rep++) {          /* 3 měření, bere se maximum (odolnost vůči přerušení OS) */
        unsigned c_1 = 0, c_2 = 0;
        uint32_t t0 = gpioTick(), now;
        uint32_t prev = gpioRead_Bits_0_31();
        do {
            uint32_t cur  = gpioRead_Bits_0_31();
            uint32_t rise = cur & ~prev;
            if (rise & (1u << PIN_IIS3DWB_INT1)) c_1++;
            if (rise & (1u << PIN_IIS3DWB_INT2)) c_2++;
            prev = cur;
            now = gpioTick();
        } while ((uint32_t)(now - t0) < 50000);
        double dt = (double)(uint32_t)(now - t0) * 1e-6;
        if (c_1 / dt > best1) best1 = c_1 / dt;
        if (c_2 / dt > best2) best2 = c_2 / dt;
    }
    VP("  D) pulzní DRDY: INT1 = %.0f Hz, INT2 = %.0f Hz (očekáváno ~26667 Hz)\n", best1, best2);
    int d1 = (best1 < 22000 || best1 > 29500);
    int d2 = (best2 < 22000 || best2 > 29500);
    if (d1) VP("   CHYBA: INT1 nemá správnou frekvenci DRDY pulzů\n");
    if (d2) VP("   CHYBA: INT2 nemá správnou frekvenci DRDY pulzů\n");
    err |= d1 | d2;

    /* úklid */
    st_write(ST_INT1_CTRL, 0x00);
    st_write(ST_INT2_CTRL, 0x00);
    st_write(ST_COUNTER_BDR1, 0x00);
    int_pins_restore();
    return err;
}

int main(void)
{
    printf("=== IIS3DWB – test osazení (SPI mode 3, CS = GPIO%d, INT1 = GPIO%d, INT2 = GPIO%d) ===\n\n",
           PIN_CS_IIS3DWB, PIN_IIS3DWB_INT1, PIN_IIS3DWB_INT2);
    if (bt_init(3) < 0) return 1;

    st_cs      = PIN_CS_IIS3DWB;
    st_who_exp = 0x7B;
    gpioSetMode(PIN_IIS3DWB_INT1, PI_INPUT);
    gpioSetMode(PIN_IIS3DWB_INT2, PI_INPUT);
    int_pins_restore();

    const bt_test_t tests[] = {
        { "Komunikace SPI: WHO_AM_I = 0x7B",          st_test_whoami },
        { "Zápis/čtení registru (bity SDI/SDO/SCK)",   st_test_regrw  },
        { "Software reset a výchozí hodnoty",          st_test_reset  },
        { "Data akcelerometru (osy X, Y, Z)",          test_data      },
        { "Self-test MEMS elementu",                   test_selftest  },
        { "Piny INT1 a INT2",                          test_int       },
    };
    int rc = bt_run_all("IIS3DWB", tests, (int)(sizeof tests / sizeof tests[0]));
    int_pins_restore();
    bt_close();
    return rc;
}
