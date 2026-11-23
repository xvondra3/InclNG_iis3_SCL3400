# TestyHWNaklonoměr – testy osazení PCB se senzory

Sada jednoduchých programů v jazyce C pro Raspberry Pi 4, které ověřují, že je deska PCB se senzorem správně osazena a zapájena. Každý program komunikuje se senzorem přes SPI, přečte identifikační registr (WHO_AM_I) a porovná ho s hodnotou z datasheetu. Případně zkontroluje i stav linek INT1 a INT2.

## Podporované senzory

| Senzor | Výrobce | Identifikační registr | Očekávaná hodnota |
|--------|---------|-----------------------|-------------------|
| IIS2ICLX | ST | `WHO_AM_I` (0x0F) | `0x6B` |
| IIS3DWB | ST | `WHO_AM_I` (0x0F) | `0x7B` |
| SCL3400-D01 | Murata | `WHOAMI` (bank 0, adresa 0x10) | `0xE0` |

Hodnoty jsou převzaty z datasheetů (IIS2ICLX Rev 7, IIS3DWB Rev 8, SCL3400-D01 Rev 4).

## Zapojení konektoru J2

Testovaná deska se k RPi4 připojuje přes 10pinový konektor J2 (barevný plochý kabel).

| Pin J2 | Barva vodiče | Signál |
|-------:|--------------|--------|
| 1 | černá | CS |
| 2 | modrá | INT2 |
| 3 | růžová | INT1 |
| 4 | šedá | 3V3 |
| 5 | zelená | GND |
| 6 | žlutá | SCL (SCK) |
| 7 | fialová | GND |
| 8 | hnědá | MOSI |
| 9 | bílá | **doplnit** (v poznámkách nečitelné) |
| 10 | červená | MISO |

> **TODO:** ověřit piny 6, 7 a 9 podle schématu desky a tabulku opravit.

### Propojení s Raspberry Pi 4

Doporučené propojení s SPI0 na 40pinové hlavici RPi. Číslo GPIO pro INT1 a INT2 si zvol podle svého zapojení.

| Signál desky | Pin RPi (header) | GPIO RPi |
|--------------|------------------|----------|
| 3V3 | 1 (nebo 17) | – |
| GND | 6 (nebo 9, 14, …) | – |
| SCK | 23 | GPIO11 (SPI0 SCLK) |
| MOSI | 19 | GPIO10 (SPI0 MOSI) |
| MISO | 21 | GPIO9 (SPI0 MISO) |
| CS | 24 | GPIO8 (SPI0 CE0) |
| INT1 | doplnit | doplnit |
| INT2 | doplnit | doplnit |

Senzory pracují s logikou 3,3 V. Nepřipojuj je na 5 V.

## Příprava Raspberry Pi

1. Zapni SPI:
   ```bash
   sudo raspi-config      # Interface Options -> SPI -> Enable
   sudo reboot
   ```
2. Ověř, že existuje zařízení SPI:
   ```bash
   ls /dev/spidev0.*      # očekávané: /dev/spidev0.0  /dev/spidev0.1
   ```
3. Nainstaluj nástroje pro překlad:
   ```bash
   sudo apt update
   sudo apt install build-essential git
   ```
4. Stáhni repozitář:
   ```bash
   git clone https://github.com/TVOJE_JMENO/NAZEV_REPA.git
   cd NAZEV_REPA
   ```

## Překlad

Zdrojové soubory se překládají samostatně do složky `build/`:

```bash
mkdir -p build
gcc -Wall -Wextra -O2 -o build/test_iis2iclx test_iis2iclx.c
gcc -Wall -Wextra -O2 -o build/test_iis3dwb  test_iis3dwb.c
gcc -Wall -Wextra -O2 -o build/test_scl3400  test_scl3400.c
```

> Názvy souborů uprav podle skutečných názvů v repozitáři.

## Použití

1. Vypni napájení RPi. Připoj desku přes J2 podle tabulky výše.
2. Zapni RPi a v adresáři repozitáře spusť program pro daný senzor:
   ```bash
   sudo ./build/test_iis2iclx
   ```
   Přístup k `/dev/spidevX.Y` obvykle vyžaduje `sudo`, nebo členství uživatele ve skupině `spi`.
3. Podle výstupu vyhodnoť desku. Výsledek je i v návratovém kódu programu (0 = OK, jinak chyba), takže se dá použít ve skriptu:
   ```bash
   sudo ./build/test_iis2iclx && echo "DESKA OK" || echo "DESKA VADNA"
   ```

## Chování testovacích programů

Každý program provede tyto kroky:

1. **Otevře SPI** (`/dev/spidev0.0`) a nastaví režim a rychlost.
   - IIS2ICLX a IIS3DWB: 8bitové slovo, SPI mód 3 (podle diagramů v datasheetu), rychlost v jednotkách MHz.
   - SCL3400: 32bitový rámec, SPI mód 0.
2. **Přečte identifikační registr** (WHO_AM_I).
   - ST senzory: odešle 2 bajty, `0x80 | 0x0F` a prázdný bajt. Odpověď je ve druhém přijatém bajtu.
   - SCL3400: odešle rámec `0x40000091` (čtení WHOAMI). Odpověď na požadavek přijde až v následujícím rámci, takže se rámec odesílá dvakrát. ID je v nejnižším bajtu odpovědi.
3. **Porovná** hodnotu s očekávanou (viz tabulka senzorů) a vypíše výsledek.
4. **Volitelná kontrola INT1/INT2:** program zkontroluje, zda jsou linky přerušení propojené a mají očekávanou úroveň.
5. **Vrátí kód:** 0 při úspěchu, nenulový při chybě (nelze otevřít SPI, špatné ID).

### Příklad výstupu

```
IIS2ICLX test
WHO_AM_I = 0x6B (ocekavano 0x6B)  ... OK
```

### Vyhodnocení chyb

| Přečtená hodnota | Pravděpodobná příčina |
|------------------|-----------------------|
| `0x00` | MISO není připojeno nebo je zkratováno na GND, senzor nemá napájení, špatně zapájený CS |
| `0xFF` | MISO ve stavu logické 1 (plovoucí vodič), CS není aktivní, senzor nekomunikuje |
| Jiná hodnota než očekávaná | špatný typ senzoru na desce, špatný SPI mód, příliš vysoká rychlost, rušení |
| Hodnota se mění při opakování | studený spoj na SCK/MISO nebo kontakt na kabelu |
| Program nenajde `/dev/spidev0.0` | SPI není zapnuté (`raspi-config`) |

### Co kontrolovat při chybě

1. Napájení 3V3 na desce, měřeno multimetrem.
2. Zapájení pinů sensoru, zkraty mezi sousedními vývody, studené spoje.
3. Správné pořadí vodičů v konektoru J2 podle tabulky.
4. Zda deska nemá osazený jiný senzor, než pro který program spouštíš.

## Zdroje

- IIS2ICLX, datasheet DS13005 Rev 7
- IIS3DWB, datasheet DS12569 Rev 8
- SCL3400-D01, datasheet Doc.No. 7878 Rev 4
