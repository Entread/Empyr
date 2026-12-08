# Empyr

A tiny real-time civilization game for the Waveshare ESP32-S3-Touch-LCD-1.54.

## Files

- `Empyr/Empyr.ino`: the game.
- `Empyr/sprites.h`: the 1-bit pixel art.
- `.github/workflows/build.yml`: compiles the game on every push and publishes it as the latest release.

## Release files

- `empyr-full.bin`: the whole firmware. Use it once, over USB, on a computer (flash at address 0x0).
- `empyr.bin`: the game alone. The board installs this one over Wi-Fi from http://empyr.local.

Update address for the board:
`https://github.com/Entread/Empyr/releases/latest/download/empyr.bin (already filled in on the board)`
