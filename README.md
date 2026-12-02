# uFlow 2026.12.2

uFlow is a Wii U game library for Aroma. This source snapshot builds the launcher and its signed update helper. The GitHub edition reads local artwork, supports manual skins, and saves diagnostic reports on the SD card.

## Install the app

On an existing uFlow installation, close uFlow and copy the GitHub release’s `uFlow.wuhb` to `SD:/wiiu/apps/uFlow/uFlow.wuhb`. Launch it from the Wii U Menu. The in-app updater uses the official signed update channel.

## Build

Use the project's devkitPPC/WUT toolchain with the Wii U SDL2, FFmpeg and other portlibs specified in `app/Makefile`. From this tree run `make -C app -j4`. The app build also builds the update helper. See [video build notes](docs/VIDEO_BUILD.md) for the video dependencies.

[Changes in 2026.12.2](docs/releases/2026.12.2.md)
