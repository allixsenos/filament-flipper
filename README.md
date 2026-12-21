<p align="center"><img src="media/logo.png" alt="Filament Flipper logo: a pixel-art filament spool with a strand that ends in a wireless symbol" width="200" /></p>

# Filament Flipper

A Flipper Zero app that reads the RFID tag on a Bambu Lab filament spool and tells you which filament it is, by name.

Hold a spool's tag to the back of the Flipper. The app shows the product and color name, for example "PLA Basic Black", and the Bambu filament code. It also shows:

- the color hex value
- the print and drying temperatures
- the filament weight, the empty spool weight and the density
- the length, diameter and spool width
- the production date
- the tag and tray IDs

## Features

- Reads a live tag. The app derives the MIFARE Classic keys of the tag from its UID (HKDF-SHA256). It needs no computer and no key dictionary.
- Scans Bambu tray UIDs into a computer over USB as a HID keyboard.
- Names the filament from a built-in catalog, with an optional tag map for near-exact names (see below).
- Opens `.nfc` files from the NFC app or from this app.
- Saves a scan to `/ext/nfc/` as a complete dump, with all keys in the sector trailers. The stock NFC app leaves the keys out.

The app is read-only. It never writes to a tag. Genuine tags carry an RSA signature over their data, so the printer rejects an edited tag.

## Screenshots

These are real screens from a Flipper Zero. `tools/screenshots.py` captured them.

### Scanning a spool

Open the app and select "Read spool tag". Hold the spool's tag to the back of the Flipper. The Flipper vibrates when it reads the tag.

<p>
  <img src="media/menu.png" alt="Main menu: Read spool tag, Open saved .nfc, About database" width="384" />
  <img src="media/scan-waiting.png" alt="Read spool tag: hold the spool tag to the back of the Flipper" width="384" />
</p>

The result screen scrolls with the Up and Down buttons. After a live scan, a Save button at the bottom stores the dump.

<p>
  <img src="media/map-pla-basic-black-1.png" alt="Result: Black, PLA Basic, code 10101, name from tag map, color #000000" width="384" />
  <img src="media/map-pla-basic-black-2.png" alt="Result, scrolled: variant A00-K0, hotend 190-230 C, nozzle min 0.20 mm, drying 55 C for 8 h" width="384" />
  <img src="media/map-pla-basic-black-3.png" alt="Result, scrolled: filament 1000 g, empty spool 250 g, full spool 1250 g, density 1.24" width="384" />
  <img src="media/map-pla-basic-black-4.png" alt="Result, scrolled: length 330 m, diameter 1.75 mm, width, production date, tag section" width="384" />
</p>

Dual-color filament shows both colors.

<img src="media/map-silk-dual-1.png" alt="Result: Neon City, PLA Silk Multi-Color, code 13903, color 1 #0047BB, color 2 #BB22A3" width="384" />

### USB tray scanner

The Flipper works like a barcode scanner, making it easier to enter the tray UID when manually creating spool entries in Spoolman, even while the spool is still in its box.

1. Connect the Flipper to a computer with a USB data cable and close qFlipper.
2. Select "USB tray scanner" from the app menu.
3. Focus the text field on the computer and hold a spool tag to the Flipper.
4. Remove the tag when the Flipper displays "Sent!". Scan the next spool as needed.

The scanner types the 16 bytes from NFC Block 9 as 32 uppercase hexadecimal characters, for example `5F390A603AAB4B8FB1524EA53B16FA77`. It sends no spaces, Enter key, or other suffix. The HID key mapping works with US and German keyboard layouts. Press Back to exit scanner mode and restore the previous USB connection mode.

### With and without the tag map

With the built-in catalog only, most spools get the same name. Sometimes the color on the tag does not match the catalog. Then the screen shows the material and the color value instead. PETG HF Red is an example: the tag stores `#BC0900`, and the catalog lists `#EB3A3A`.

| | With the tag map | Catalog only (default) |
| --- | --- | --- |
| PLA Basic Black | <img src="media/map-pla-basic-black-1.png" alt="Black, PLA Basic, name from tag map" width="256" /> | <img src="media/catalog-pla-basic-black-1.png" alt="Black, PLA Basic, name from catalog" width="256" /> |
| PETG HF Red | <img src="media/map-petg-hf-red-1.png" alt="Red, PETG HF, name from tag map" width="256" /> | <img src="media/catalog-petg-hf-red-1.png" alt="PETG HF, color name not in database, color #BC0900" width="256" /> |
| PLA Matte Sakura Pink | <img src="media/map-matte-pink-1.png" alt="Sakura Pink, PLA Matte, code 11201, name from tag map" width="256" /> | <img src="media/catalog-matte-pink-1.png" alt="Sakura Pink, PLA Matte, code 11201, name from catalog" width="256" /> |

### About database

"About database" shows where each database came from.

<p>
  <img src="media/about-1.png" alt="About: catalog from SD card, SpoolmanDB commit and date" width="384" />
  <img src="media/about-2.png" alt="About: tag map from SD card, Bambu-Lab-RFID-Library commit, 312 rows" width="384" />
</p>

## Databases

The app uses two databases. Both are plain TSV text. The app reads them when it starts, so a database update never needs a new build.

| Database | Source | License | Where it lives | What it adds |
| --- | --- | --- | --- | --- |
| Catalog | [MeltingSpool/SpoolmanDB](https://github.com/MeltingSpool/SpoolmanDB) | MIT | Built in. A copy at `apps_data/filament_flipper/catalog.tsv` on the SD card replaces it. | Names, filament codes, empty spool weight, density |
| Tag map | [queengooborg/Bambu-Lab-RFID-Library](https://github.com/queengooborg/Bambu-Lab-RFID-Library) | GPL-3.0 | Optional, only on the SD card at `apps_data/filament_flipper/bambu.tsv` | The IDs stored on each tag, so names match exactly |

A tag does not store its color name. It stores a variant ID (`A00-K0`), a material ID (`GFA00`), a material type (`PLA Basic`) and a color value (`#000000`).

- With the catalog only, the app matches the material type and color value. We tested this on the 9,572 tag dumps in the RFID library. It names 96.9% correctly and 0.4% wrongly. The other 2.7% show the material type and color value without a name. Some tags store a color that is different from the catalog color, and a few tags store no color.
- With the tag map, the app matches the variant ID, which names 99.8% correctly. That figure is in-sample, because the tag map comes from the same dumps. The name comes from the tag map. The catalog adds the spool weight and density by filament code.

The result screen says where the name came from and whether more than one name fits the tag. "About database" shows which source commit each database comes from.

### Updating the databases

With the Flipper connected over USB, and qFlipper closed:

```sh
make update-db
```

This fetches both sources and writes `build/db/catalog.tsv` and `build/db/bambu.tsv`. Then it copies them to the SD card. `REF=<commit or tag>` pins a source commit. `make db` only writes the files. You can also copy them to `apps_data/filament_flipper/` with qFlipper.

The app also contains a copy of the catalog, which it uses when the SD card has no copy. To refresh it, run `make builtin-catalog` and rebuild.

### How the generator makes the tag map

`tools/build_db.py bambu` reads every tag dump in the RFID library and the tables in its README.

- It normalizes variant IDs (`A00-K00` and `A00-K0` are the same color).
- Sometimes the library files identical tag data under several names. Then the name that the library README lists wins. A name with less than a fifth of the scans of the top name is a misfiled dump, and the generator drops it. Real ties stay as "Name A / Name B".
- README rows with a variant ID but no scanned tag become variant-only entries.

## Testing

```sh
tools/build_db.py bambu   # once, for the library dumps and the tag map
make test
```

The test compiles the key derivation, parser and lookup for the host. Then it runs them on every dump in the RFID library. It checks that the derived keys equal the keys in each dump, and that every dump parses. It also reports the naming accuracy with and without the tag map. It fails on a key mismatch or a parse failure.

## Toolchain

Build the app with [ufbt](https://github.com/flipperdevices/flipperzero-ufbt) against the SDK of the firmware on the Flipper. The app only runs on firmware with the same API major version. For Unleashed `unlshd-097`:

```sh
uv tool install ufbt
ufbt update --hw-target=f7 --url=https://github.com/DarkFlippers/unleashed-firmware/releases/download/unlshd-097/flipper-z-f7-sdk-unlshd-097.zip
make build
make launch
```

After a firmware update, point ufbt at the new firmware's SDK and rebuild.

## Credits

- Bambu Lab filament data: [MeltingSpool/SpoolmanDB](https://github.com/MeltingSpool/SpoolmanDB).
- Tag dumps and the key derivation method: [queengooborg/Bambu-Lab-RFID-Library](https://github.com/queengooborg/Bambu-Lab-RFID-Library) and [Bambu-Lab-RFID-Tag-Guide](https://github.com/queengooborg/Bambu-Lab-RFID-Tag-Guide).
- [uzyn/flipper-bambu](https://github.com/uzyn/flipper-bambu), an NFC app parser plugin for the same tags.

## License

MIT. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). You generate the optional tag map on your own machine, and it is GPL-3.0. It is never part of this repository or of the built app.
