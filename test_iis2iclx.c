/*
 * test_iis2iclx.c – test osazení/zapájení senzoru IIS2ICLX (SPI, mode 3)
 *
 * Testy: WHO_AM_I (0x6B) -> zápis/čtení registru -> reset -> data X/Y -> self-test
 * Při chybě vypíše příčinu a opakuje selhaný test ve smyčce (Ctrl+C = konec).
 *
 * Build: gcc -O2 -Wall -o test_iis2iclx test_iis2iclx.c -lpigpio -lrt -lpthread -lm
 * Run  : sudo ./test_iis2iclx
 */
#include "bt_st.h"

#define IIS2ICLX_CTRL9_XL   0x18
#define LSB_G_2G            0.000061          /* ±2 g: 0.061 mg/LSB */

/* Základní konfigurace senzoru pro SPI – volá se na začátku programu (main)
 * a znovu před každým testem, který senzor resetuje.
 * Dle datasheetu pro SPI: I2C_disable = 1 (CTRL4_C) a DEVICE_CONF = 1 (CTRL9_XL),
 * obojí je nutné nastavit i po každém software resetu. */
static void iis2iclx_config(void)
{
    st_reset();                          /* SW reset (vrátí všechny registry na default) */
    st_write(ST_CTRL4_C, 0x04);          /* I2C_disable = 1 -> I2C vypnuto, jen SPI       */
    st_write(IIS2ICLX_CTRL9_XL, 0xE2);   /* DEVICE_CONF = 1 (default 0xE0)                */
    st_write(ST_CTRL3_C, 0x44);          /* BDU = 1, IF_INC = 1                           */
}

static void dev_init(uint8_t ctrl1_xl)
{
    iis2iclx_config();
    st_write(ST_CTRL1_XL, ctrl1_xl);
}

/* test resetu + obnovení konfigurace (reset by jinak I2C opět zapnul) */
static int test_reset(int v)
{
    int r = st_test_reset(v);
    iis2iclx_config();
    return r;
}

static int test_data(int v)
{
    st_stats_t s;
    int err = 0;

    dev_init(0x4C);                      /* ODR 104 Hz, ±2 g */
    gpioDelay(100000);
    if (st_collect(2, 40, 5, &s) < 0) {
        VP("  CHYBA: XLDA (data ready) se nenastavil do ~200 ms -> senzor negeneruje data\n"
           "   Tip: napájení VDD/VDD_IO, studený spoj pinu, chybná konfigurace po resetu.\n");
        return 1;
    }
    const char *ax[2] = { "X", "Y" };
    for (int a = 0; a < 2; a++) {
        VP("  osa %s: průměr %+.4f g, p-p %d LSB, sd %.2f LSB (%.2f mg)\n", ax[a],
           s.mean[a] * LSB_G_2G, s.maxv[a] - s.minv[a], s.sd[a], s.sd[a] * LSB_G_2G * 1000);
        if (s.maxv[a] == s.minv[a]) {
            VP("   CHYBA: osa %s je zamrzlá (žádný šum) -> data nejsou čtena správně / MISO uvázlé\n", ax[a]);
            err = 1;
        }
        if (s.sd[a] * LSB_G_2G > 0.05)
            VP("   VAROVÁNÍ: velký šum osy %s – hýbe se deska / vibrace?\n", ax[a]);
    }
    double mag = sqrt(pow(s.mean[0] * LSB_G_2G, 2) + pow(s.mean[1] * LSB_G_2G, 2));
    VP("  |a_xy| = %.4f g (musí být <= ~1 g)\n", mag);
    if (mag > 1.2) {
        VP("   CHYBA: nereálné zrychlení v rovině XY -> vadný senzor nebo chybné čtení\n");
        err = 1;
    }
    return err;
}

static int test_selftest(int v)
{
    st_stats_t off, on;
    int err = 0;

    dev_init(0x4C);                      /* 104 Hz, ±2 g */
    gpioDelay(100000);
    if (st_collect(2, 16, 5, &off) < 0) { VP("  CHYBA: žádná data (XLDA)\n"); return 1; }

    st_write(ST_CTRL5_C, 0x01);          /* ST0_XL = 1: kladný self-test */
    gpioDelay(100000);
    int r = st_collect(2, 16, 5, &on);
    st_write(ST_CTRL5_C, 0x00);
    if (r < 0) { VP("  CHYBA: žádná data (XLDA) při self-testu\n"); return 1; }

    const char *ax[2] = { "X", "Y" };
    for (int a = 0; a < 2; a++) {
        double d = fabs(on.mean[a] - off.mean[a]) * LSB_G_2G * 1000.0;   /* mg */
        VP("  osa %s: změna při self-testu %.2f mg (datasheet: 1 .. 15 mg)\n", ax[a], d);
        if (d < 1.0 || d > 15.0) err = 1;
    }
    if (err) VP("   Tip: self-test mimo limity -> poškozený MEMS element (přehřátí při pájení,\n"
                "        mechanické poškození), nebo vadný čip.\n");
    return err;
}

int main(void)
{
    printf("=== IIS2ICLX – test osazení (SPI mode 3, CS = GPIO%d) ===\n\n", PIN_CS_IIS2ICLX);
    if (bt_init(3) < 0) return 1;

    st_cs      = PIN_CS_IIS2ICLX;
    st_who_exp = 0x6B;

    iis2iclx_config();                   /* I2C off, DEVICE_CONF, BDU, IF_INC */

    const bt_test_t tests[] = {
        { "Komunikace SPI: WHO_AM_I = 0x6B",          st_test_whoami },
        { "Zápis/čtení registru (bity SDI/SDO/SCK)",   st_test_regrw  },
        { "Software reset a výchozí hodnoty",          test_reset     },
        { "Data akcelerometru (osy X, Y)",             test_data      },
        { "Self-test MEMS elementu",                   test_selftest  },
    };
    int rc = bt_run_all("IIS2ICLX", tests, (int)(sizeof tests / sizeof tests[0]));
    bt_close();
    return rc;
}
