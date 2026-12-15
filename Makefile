# Filament Flipper build targets. ufbt must point at the SDK of the
# firmware on the Flipper (see README, "Toolchain").

REF ?= origin/main
FLIP_PORT ?= $(firstword $(wildcard /dev/cu.usbmodemflip_*))
DB_DIR := /ext/apps_data/filament_flipper
FLIPPER_STORAGE = uv run -q --with pyserial --with colorlog --with heatshrink2 \
	python $(HOME)/.ufbt/current/scripts/storage.py -p $(FLIP_PORT)

.PHONY: db update-db builtin-catalog test build launch clean

# Generate both databases into build/db/ from the latest sources.
db:
	python3 tools/build_db.py catalog --ref $(REF)
	python3 tools/build_db.py bambu --ref $(REF)

# Generate both databases and copy them to the Flipper's SD card.
# No rebuild needed: the app reads them at start.
update-db: db
	$(FLIPPER_STORAGE) mkdir $(DB_DIR) || true
	$(FLIPPER_STORAGE) send build/db/catalog.tsv $(DB_DIR)/catalog.tsv
	$(FLIPPER_STORAGE) send build/db/bambu.tsv $(DB_DIR)/bambu.tsv

# Regenerate the catalog compiled into the app (the default with no SD copy).
builtin-catalog:
	python3 tools/build_db.py builtin --ref $(REF)

# Run the C code on the host against every dump in the RFID library.
test:
	python3 tools/host_test.py

build:
	ufbt

# Install to the Flipper and start the app.
launch:
	ufbt launch FLIP_PORT=$(FLIP_PORT)

clean:
	rm -rf dist build tests/host_harness
	ufbt -c
