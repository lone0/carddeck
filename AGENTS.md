# CardDeck

## Purpose

CardDeck is a text-oriented interface made of fullscreen cards, not a desktop.
Keep cards text-based and the card interaction central when extending the
project. Sway, Wayland and terminal emulators are implementation tools, not
the product's user interface. Do not introduce graphical launchers, browser
cards or other graphical interfaces as substitutes for text cards.

## Where to start

- Read `README.md` for supported targets, build steps, board-adding guidance
  and the disk warning.
- Read `DESIGN.md` for design decisions and their reasons; keep it current
  when those decisions change.
- `configs/` contains the Buildroot defconfig for each target.
- `board/carddeck/overlay/` contains shared card configuration and OSD scripts;
  `board/carddeck/<target>/` contains target-specific files.
- `package/card-monitor/` contains the Buildroot package, C source and tests
  for the monitor card.
- `buildroot/` is the pinned upstream Buildroot submodule. The external tree is
  defined by `external.desc`, `external.mk` and `Config.in`.

The current configuration uses Sway and Foot. F8/F9 switch fullscreen cards;
the Sway OSD briefly shows the focused card's index and title. Cog and WPE
WebKit are included to support future AI-agent access to web pages, but no
browser card is started and agent integration is not implemented. Preserve
the browser capability when changing or replacing these packages.

## Extending CardDeck

- Support multiple hardware targets with separate
  `configs/carddeck_<target>_defconfig` files. Reuse upstream Buildroot board
  support where appropriate; put additional board-specific overlays, kernel
  configuration, device trees, firmware configuration and image scripts under
  `board/carddeck/<target>/`, rather than modifying the submodule.
- List the shared root filesystem overlay before the target overlay, allowing
  board-specific files to override it. Use `$(BR2_EXTERNAL_CARDDECK_PATH)` for
  paths into this tree. Review input, display, startup, boot and storage
  assumptions for each board; do not claim hardware support without testing it.
- If a board needs changes to a Buildroot package, including Sway or a display
  server, keep numbered patches in
  `board/carddeck/<target>/patches/<package>/` and add the target patch
  directory to `BR2_GLOBAL_PATCH_DIR` without discarding existing entries.
  Do not edit the Buildroot submodule or generated package sources. Prefer
  upstreaming generally useful changes. After changing a patch, use the
  package's `-dirclean` target before rebuilding; interface changes may
  require a full rebuild. Never rebuild a filesystem used by a running guest.
- Put buildable CardDeck components in Buildroot packages. Preserve the
  monitor's in-place updates and OSD behavior when modifying them.
- Use a separate Buildroot output directory per target. Rebuilding an image
  recreates its filesystem: never rebuild or overwrite a disk used by a running
  VM, and preserve guest data. Check the target launcher or flashing procedure
  for its image location.
- Run `python3 -m unittest discover -s package/card-monitor/tests` for monitor
  changes. For target or overlay changes, validate the configuration and build
  an isolated image; boot-test it when feasible.
