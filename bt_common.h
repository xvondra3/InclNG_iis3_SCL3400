/*
 * bt_common.h  –  společný základ testovacích programů (RPi4, pigpio + spidev)
 *
 * SPI sběrnice : /dev/spidev0.0  (SCLK=GPIO11, MOSI=GPIO10, MISO=GPIO9)
 * Chip-selecty : řízené ručně přes GPIO (hardwarový CE0 se nepoužívá),
 *                takže lze CS libovolně přeřadit změnou čísel níže.
 */
#ifndef BT_COMMON_H
#define BT_COMMON_H

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
#include <pigpio.h>

/* ================= NASTAVENÍ PINŮ (BCM číslování GPIO) =================
 *  >>> UPRAV PODLE SVÉHO ZAPOJENÍ <<<                                     */
#define PIN_CS_IIS2ICLX    6
#define PIN_CS_SCL3400     6
#define PIN_CS_IIS3DWB    13
#define PIN_IIS3DWB_INT1  26
#define PIN_IIS3DWB_INT2  19

#define SPI_DEV   "/dev/spidev0.0"
#define SPI_HZ    500000          /* 2 MHz (SCL3400 doporučuje 2-4 MHz, ST max 10 MHz) */

#define VP(...)  do { if (v) printf(__VA_ARGS__); } while (0)

static volatile sig_atomic_t bt_running = 1;
static int bt_spi_fd = -1;

static void bt_sig(int s) { (void)s; bt_running = 0; }

/* spi_mode: 0 (SCL3400) nebo 3 (ST senzory) */
static int bt_init(int spi_mode)
{
    if (gpioInitialise() < 0) {
        fprintf(stderr, "gpioInitialise() selhalo – spouštíš přes sudo? "
                        "Neběží pigpiod? (sudo killall pigpiod)\n");
        return -1;
    }
    gpioSetSignalFunc(SIGINT,  bt_sig);
    gpioSetSignalFunc(SIGTERM, bt_sig);

    /* všechny CS do log.1, aby při testu jednoho senzoru ostatní nerušily MISO */
    const int cs[] = { PIN_CS_IIS2ICLX, PIN_CS_SCL3400, PIN_CS_IIS3DWB };
    for (unsigned i = 0; i < sizeof cs / sizeof cs[0]; i++) {
        gpioSetMode(cs[i], PI_OUTPUT);
        gpioWrite(cs[i], 1);
    }

    bt_spi_fd = open(SPI_DEV, O_RDWR);
    if (bt_spi_fd < 0) {
        perror("open " SPI_DEV " (je zapnuté SPI? sudo raspi-config nonint do_spi 0)");
        return -1;
    }
    uint8_t  mode = (uint8_t)(spi_mode | SPI_NO_CS);   /* CS řídíme ručně */
    uint8_t  bits = 8;
    uint32_t hz   = SPI_HZ;
    if (ioctl(bt_spi_fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(bt_spi_fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(bt_spi_fd, SPI_IOC_WR_MAX_SPEED_HZ, &hz) < 0) {
        perror("ioctl SPI");
        return -1;
    }
    return 0;
}

static void bt_close(void)
{
    gpioWrite(PIN_CS_IIS2ICLX, 1);
    gpioWrite(PIN_CS_SCL3400, 1);
    gpioWrite(PIN_CS_IIS3DWB, 1);
    if (bt_spi_fd >= 0) close(bt_spi_fd);
    gpioTerminate();
}

/* Jedna SPI transakce s ručně řízeným CS. Vrací 0 = OK. */
static int bt_xfer(int cs_pin, const uint8_t *tx, uint8_t *rx, int n)
{
    struct spi_ioc_transfer t;
    memset(&t, 0, sizeof t);
    t.tx_buf        = (unsigned long)(uintptr_t)tx;
    t.rx_buf        = (unsigned long)(uintptr_t)rx;
    t.len           = (uint32_t)n;
    t.speed_hz      = SPI_HZ;
    t.bits_per_word = 8;

    gpioWrite(cs_pin, 0);
    int r = ioctl(bt_spi_fd, SPI_IOC_MESSAGE(1), &t);
    gpioWrite(cs_pin, 1);
    return (r < 0) ? -1 : 0;
}

/* ---------- běh testů + smyčka pro osciloskop při chybě ---------- */
typedef int (*bt_test_fn)(int verbose);          /* 0 = OK, nenulové = chyba */
typedef struct { const char *name; bt_test_fn fn; } bt_test_t;

static int bt_run_all(const char *title, const bt_test_t *t, int n)
{
    for (int i = 0; i < n && bt_running; i++) {
        printf("---- [%d/%d] %s ----\n", i + 1, n, t[i].name);
        if (t[i].fn(1) == 0) { printf("  => OK\n\n"); continue; }

        printf("  => CHYBA!\n\n");
        printf(">>> %s: test \"%s\" selhal.\n", title, t[i].name);
        printf(">>> Spouštím nekonečnou smyčku tohoto testu – můžeš měřit osciloskopem.\n");
        printf(">>> Konec: Ctrl+C\n\n");

        unsigned long cnt = 0, bad = 0;
        while (bt_running) {
            if (t[i].fn(0)) bad++;
            cnt++;
            if (cnt % 10 == 0) {
                printf("\r    opakování: %lu, z toho chybných: %lu    ", cnt, bad);
                fflush(stdout);
            }
            gpioDelay(2000);
        }
        printf("\n    Smyčka ukončena: %lu opakování, %lu chybných.\n", cnt, bad);
        return 1;
    }
    if (!bt_running) { printf("\nPřerušeno uživatelem.\n"); return 2; }
    printf("==============================================\n");
    printf("  %s: VŠECHNY TESTY V POŘÁDKU\n", title);
    printf("==============================================\n");
    return 0;
}

#endif
