/*
 * test_scl3400.c – test osazení/zapájení inklinometru Murata SCL3400-D01
 *
 * SPI mode 0, 32bitové rámce s CRC, "off-frame" protokol (odpověď přijde až
 * v dalším rámci), min. 10 us mezi rámci. Start-up dle datasheetu (tab. 10).
 *
 * Testy: WHOAMI (0xE0) + CRC -> start-up sekvence a STATUS/ERR_FLAG -> data X/Y/teplota
 * Při chybě vypíše příčinu a opakuje selhaný test ve smyčce (Ctrl+C = konec).
 *
 * Build: gcc -O2 -Wall -o test_scl3400 test_scl3400.c -lpigpio -lrt -lpthread -lm
 * Run  : sudo ./test_scl3400
 */
#include "bt_common.h"

#define CS   PIN_CS_SCL3400

/* hotové rámce z datasheetu (tab. 14), včetně CRC */
#define F_READ_ACC_X   0x040000F7u
#define F_READ_ACC_Y   0x080000FDu
#define F_READ_TEMP    0x140000EFu
#define F_READ_STATUS  0x180000E5u
#define F_READ_ERR1    0x1C0000E3u
#define F_READ_ERR2    0x200000C1u
#define F_READ_WHOAMI  0x40000091u
#define F_MODE_B       0xB4000338u     /* ±1.1 g (±90°), 16384 LSB/g, filtr 40 Hz */
#define F_SW_RESET     0xB4002098u
#define F_WAKEUP       0xB400001Fu

#define LSB_PER_G_B    16384.0

/* CRC-8, poly 0x1D, init 0xFF, výstup negovaný (z datasheetu, kap. 5.2) */
static uint8_t scl_crc8(uint32_t data)
{
    uint8_t crc = 0xFF;
    for (int bit = 31; bit > 7; bit--) {
        uint8_t b = (uint8_t)((data >> bit) & 1);
        uint8_t t = (uint8_t)(crc & 0x80);
        if (b) t ^= 0x80;
        crc = (uint8_t)(crc << 1);
        if (t) crc ^= 0x1D;
    }
    return (uint8_t)~crc;
}

/* jeden 32bitový rámec; vrací odpověď na PŘEDCHOZÍ rámec */
static uint32_t scl_xfer(uint32_t tx)
{
    uint8_t t[4] = { (uint8_t)(tx >> 24), (uint8_t)(tx >> 16), (uint8_t)(tx >> 8), (uint8_t)tx };
    uint8_t r[4] = { 0, 0, 0, 0 };
    bt_xfer(CS, t, r, 4);
    gpioDelay(30);                                  /* >= 10 us mezi rámci (CS high) */
    return ((uint32_t)r[0] << 24) | ((uint32_t)r[1] << 16) | ((uint32_t)r[2] << 8) | r[3];
}

typedef struct {
    uint32_t raw;
    unsigned rs;        /* 0 = start-up, 1 = OK, 3 = chyba */
    int16_t  data;
    int      crc_ok;
    int      op_ok;     /* opcode v odpovědi odpovídá požadavku */
} scl_resp_t;

static void scl_decode(uint32_t raw, uint32_t req, scl_resp_t *o)
{
    o->raw    = raw;
    o->rs     = (raw >> 24) & 3;
    o->data   = (int16_t)((raw >> 8) & 0xFFFF);
    o->crc_ok = (scl_crc8(raw) == (raw & 0xFF));
    o->op_ok  = ((raw >> 26) == (req >> 26));
}

/* přečte registr: pošle požadavek a pak "NOP" (WHOAMI – bez vedlejších účinků) */
static void scl_read(uint32_t req, scl_resp_t *o)
{
    scl_xfer(req);
    scl_decode(scl_xfer(F_READ_WHOAMI), req, o);
}

/* start-up sekvence dle datasheetu; r3 = první odpověď po vymazání STATUS (RS má být 01) */
static void scl_start(scl_resp_t *r3)
{
    scl_xfer(F_WAKEUP);    gpioDelay(5000);         /* wake up (z power-down), >= 3 ms */
    scl_xfer(F_SW_RESET);  gpioDelay(10000);        /* SW reset, >= 3 ms               */
    scl_xfer(F_MODE_B);    gpioDelay(100000);       /* režim B, ustálení 100 ms        */
    scl_xfer(F_READ_STATUS);                        /* odpověď = na MODE_B (RS 11)     */
    scl_xfer(F_READ_STATUS);                        /* odpověď = STATUS před smazáním  */
    scl_decode(scl_xfer(F_READ_WHOAMI), F_READ_STATUS, r3);   /* STATUS po smazání   */
}

static void print_status_bits(uint16_t d)
{
    static const struct { int bit; const char *name, *hint; } f[] = {
        { 9, "DIGI1",  "chyba digitální části – SW/HW reset" },
        { 8, "DIGI2",  "chyba digitální části – SW/HW reset" },
        { 7, "CLK",    "chyba hodin" },
        { 6, "SAT",    "signál saturován (příliš velké zrychlení nebo vadný čip)" },
        { 5, "TEMP",   "chyba teplotní cesty" },
        { 4, "PWR",    "po startu/resetu normální; jinak chyba napájení (VDD/DVIO 3.0-3.6 V?)" },
        { 3, "MEM",    "chyba paměti – možná vadný čip" },
        { 2, "PD",     "senzor je v power-down" },
        { 1, "MODE_CHANGE", "změna režimu (po našem příkazu normální)" },
        { 0, "PIN_CONTINUITY", "vnitřní přerušení spojení pinů -> ZKONTROLUJ PÁJENÍ pinů senzoru" },
    };
    for (unsigned i = 0; i < sizeof f / sizeof f[0]; i++)
        if (d & (1u << f[i].bit))
            printf("     STATUS bit %d  %-15s %s\n", f[i].bit, f[i].name, f[i].hint);
}

static void print_err_flags(void)
{
    scl_resp_t e1, e2;
    scl_read(F_READ_ERR1, &e1);
    scl_read(F_READ_ERR2, &e2);
    printf("   ERR_FLAG1 = 0x%04X, ERR_FLAG2 = 0x%04X\n", (uint16_t)e1.data, (uint16_t)e2.data);
    uint16_t f2 = (uint16_t)e2.data, f1 = (uint16_t)e1.data;
    if (f1 & 0x0800) printf("     ERR_FLAG1: ADC_SAT\n");
    if (f1 & 0x07FE) printf("     ERR_FLAG1: AFE_SAT\n");
    if (f1 & 0x0001) printf("     ERR_FLAG1: MEM (chyba paměti)\n");
    if (f2 & 0x4000) printf("     ERR_FLAG2: D_EXT_C – chyba připojení externího kondenzátoru (digitální)\n");
    if (f2 & 0x2000) printf("     ERR_FLAG2: A_EXT_C – chyba připojení externího kondenzátoru (analogový)\n");
    if (f2 & 0x1000) printf("     ERR_FLAG2: AGND – chyba připojení analogové zemi (pájení GND pinů)\n");
    if (f2 & 0x0800) printf("     ERR_FLAG2: VDD – chyba napájecího napětí\n");
    if (f2 & 0x0080) printf("     ERR_FLAG2: MEMORY_CRC\n");
    if (f2 & 0x0020) printf("     ERR_FLAG2: APWR\n");
    if (f2 & 0x0008) printf("     ERR_FLAG2: VREF\n");
    if (f2 & 0x0004) printf("     ERR_FLAG2: APWR_2\n");
    if (f2 & 0x0002) printf("     ERR_FLAG2: TEMP\n");
    if (f2 & 0x0001) printf("     ERR_FLAG2: CLK\n");
}

/* ------------------------------ testy ------------------------------ */

static int test_comm(int v)
{
    int bad = 0;
    scl_resp_t r, fb = { 0, 0, 0, 0, 0 };

    scl_xfer(F_WAKEUP);   gpioDelay(5000);
    scl_xfer(F_SW_RESET); gpioDelay(10000);

    for (int i = 0; i < 20; i++) {
        scl_read(F_READ_WHOAMI, &r);
        int ok = r.crc_ok && r.op_ok && ((r.data & 0xFF) == 0xE0);
        if (!ok) { if (!bad) fb = r; bad++; }
        gpioDelay(100);
    }
    if (bad == 0) {
        VP("  WHOAMI = 0x%02X (OK), CRC i opcode odpovědi souhlasí, 20x za sebou\n", r.data & 0xFF);
        return 0;
    }
    VP("  WHOAMI: špatně %d z 20; první chybná odpověď = 0x%08X "
       "(WHOAMI=0x%02X, CRC %s, opcode %s)\n", bad, fb.raw, fb.data & 0xFF,
       fb.crc_ok ? "OK" : "ŠPATNĚ", fb.op_ok ? "OK" : "ŠPATNĚ");
    if (fb.raw == 0x00000000u)
        VP("   Tip: MISO pořád v log.0 -> senzor neodpovídá: napájení (VDD, DVIO 3.0-3.6 V),\n"
           "        pájení CSB/SCK/MOSI/MISO, zkrat MISO na GND, špatné GPIO pro CS.\n");
    else if (fb.raw == 0xFFFFFFFFu)
        VP("   Tip: MISO pořád v log.1/plave -> senzor nenapájen, nezapájený CSB nebo MISO,\n"
           "        zkrat MISO na VDD.\n");
    else
        VP("   Tip: odpověď přichází, ale chybná -> zkontroluj SCK a MOSI (pájení, zkraty,\n"
           "        přeslech), studený spoj; zkus snížit SPI_HZ.\n");
    if (bad < 20) VP("   Tip: chyba je jen občasná -> studený spoj / špatný kontakt.\n");
    return 1;
}

static int test_startup(int v)
{
    scl_resp_t s;
    scl_start(&s);

    /* Kritérium dle datasheetu: RS = 01. Bity PWR (4) a MODE_CHANGE (1) jsou po startu,
     * resp. po našem přepnutí režimu, očekávané a ignorují se. */
    const uint16_t benign = 0x0012;
    uint16_t unexpected = (uint16_t)s.data & 0x03FF & (uint16_t)~benign;
    int ok = s.crc_ok && s.op_ok && s.rs == 1 && unexpected == 0;
    if (ok) {
        VP("  start-up OK: RS = 01, CRC OK, STATUS = 0x%04X (bity PWR/MODE_CHANGE jsou po startu normální)\n",
           (uint16_t)s.data);
        return 0;
    }
    VP("  start-up NEÚSPĚŠNÝ: odpověď 0x%08X, RS = %u%u (očekáváno 01), STATUS = 0x%04X, CRC %s\n",
       s.raw, (s.rs >> 1) & 1, s.rs & 1, (uint16_t)s.data, s.crc_ok ? "OK" : "ŠPATNĚ");
    if (!s.crc_ok || !s.op_ok) {
        VP("   Tip: komunikace je nespolehlivá (viz předchozí test).\n");
        return 1;
    }
    if (s.rs == 0) VP("   Tip: senzor hlásí 'start-up in progress' – napájení se ustaluje? Zkontroluj VDD/DVIO.\n");
    if (v) {
        print_status_bits((uint16_t)s.data);
        print_err_flags();
    }
    return 1;
}

static int test_data(int v)
{
    scl_resp_t rx, ry, rt, st;
    scl_start(&st);

    const int N = 50, DISCARD = 10;
    double sx = 0, sy = 0, qx = 0, qy = 0, tsum = 0;
    int minx = 32767, maxx = -32768, miny = 32767, maxy = -32768;
    int comm_err = 0;

    for (int i = 0; i < N + DISCARD; i++) {
        scl_read(F_READ_ACC_X, &rx);
        scl_read(F_READ_ACC_Y, &ry);
        scl_read(F_READ_TEMP,  &rt);
        gpioDelay(2000);
        if (i < DISCARD) continue;
        if (!rx.crc_ok || !ry.crc_ok || !rt.crc_ok ||
            !rx.op_ok  || !ry.op_ok  || !rt.op_ok  ||
            rx.rs != 1 || ry.rs != 1 || rt.rs != 1) { comm_err++; continue; }
        sx += rx.data; sy += ry.data;
        qx += (double)rx.data * rx.data; qy += (double)ry.data * ry.data;
        if (rx.data < minx) minx = rx.data;
        if (rx.data > maxx) maxx = rx.data;
        if (ry.data < miny) miny = ry.data;
        if (ry.data > maxy) maxy = ry.data;
        tsum += rt.data;
    }
    int good = N - comm_err;
    if (good < N / 2) {
        VP("  CHYBA: %d z %d měření mělo chybný CRC/opcode/RS\n", comm_err, N);
        if (v) { print_status_bits((uint16_t)rx.data); print_err_flags(); }
        return 1;
    }
    int err = 0;
    if (comm_err) { VP("  CHYBA: %d z %d měření mělo chybný CRC/opcode/RS\n", comm_err, N); err = 1; }

    double mx = sx / good, my = sy / good;
    double sdx = sqrt(fmax(qx / good - mx * mx, 0)), sdy = sqrt(fmax(qy / good - my * my, 0));
    double temp = -273.0 + (tsum / good) / 18.9;
    double gx = mx / LSB_PER_G_B, gy = my / LSB_PER_G_B;
    double mag = sqrt(gx * gx + gy * gy);

    VP("  osa X: průměr %+.4f g, p-p %d LSB, sd %.2f LSB\n", gx, maxx - minx, sdx);
    VP("  osa Y: průměr %+.4f g, p-p %d LSB, sd %.2f LSB\n", gy, maxy - miny, sdy);
    VP("  |a_xy| = %.4f g, teplota = %.1f °C\n", mag, temp);

    if (maxx == minx || maxy == miny) {
        VP("   CHYBA: některá osa je zamrzlá (žádný šum) -> senzor nebo čtení nefunguje\n");
        err = 1;
    }
    if (mag > 1.15) {
        VP("   CHYBA: |a| > 1.15 g – mimo rozsah režimu B (±1.1 g) / saturace\n");
        err = 1;
    }
    if (temp < -10.0 || temp > 70.0) {
        VP("   CHYBA: teplota %.1f °C je nereálná -> vadná teplotní cesta senzoru\n", temp);
        err = 1;
    }
    if (sdx / LSB_PER_G_B > 0.01 || sdy / LSB_PER_G_B > 0.01)
        VP("   VAROVÁNÍ: velký šum – vibrace / hýbe se deska?\n");
    return err;
}

int main(void)
{
    /* ověření vlastní CRC proti rámcům z datasheetu (ochrana proti překlepu v kódu) */
    static const uint32_t frames[] = { F_READ_ACC_X, F_READ_ACC_Y, F_READ_TEMP, F_READ_STATUS,
                                       F_READ_ERR1, F_READ_ERR2, F_READ_WHOAMI, F_MODE_B,
                                       F_SW_RESET, F_WAKEUP };
    for (unsigned i = 0; i < sizeof frames / sizeof frames[0]; i++)
        if (scl_crc8(frames[i]) != (frames[i] & 0xFF)) {
            fprintf(stderr, "Interní chyba: CRC rámce 0x%08X nesedí s datasheetem\n", frames[i]);
            return 3;
        }

    printf("=== SCL3400-D01 – test osazení (SPI mode 0, CS = GPIO%d) ===\n\n", CS);
    if (bt_init(0) < 0) return 1;

    const bt_test_t tests[] = {
        { "Komunikace SPI: WHOAMI = 0xE0 + CRC",           test_comm    },
        { "Start-up sekvence, STATUS a ERR_FLAG",          test_startup },
        { "Data: akcelerace X, Y a teplota",               test_data    },
    };
    int rc = bt_run_all("SCL3400-D01", tests, (int)(sizeof tests / sizeof tests[0]));
    bt_close();
    return rc;
}
