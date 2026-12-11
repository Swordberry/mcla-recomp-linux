# Midnight Club: Los Angeles — native Linux (RecompLauncher)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

Linux release packaging for [RenanQueiroz/mcla-recomp](https://github.com/RenanQueiroz/mcla-recomp) (a fork of holdmysocks/mcla-recomp), built for [RecompLauncher](https://recomplauncher.com).

This repo ships **code only**. The release does not contain any game data. When you install it in RecompLauncher, it copies the game files from your own Midnight Club: Los Angeles (Xbox 360) disc image.

## Install

Add this project in RecompLauncher (or open the listing) and point setup at your own Midnight Club: Los Angeles disc (`.iso`, title id `545407F8`). The launcher keeps it updated when a new release is published.

## What’s in a release

- `MidnightClubLA-Linux-x64.tar.gz` — portable folder (launcher install)
- `MidnightClubLA-Linux-x64.AppImage` — same build as a single file
- `recomplauncher.json` — launcher manifest (at archive root and inside the AppImage)

## How updates work

A scheduled GitHub Action checks `RenanQueiroz/mcla-recomp` for new releases, builds the Linux binary from that source against the committed generated code (no disc image in CI), and publishes a matching release here. RecompLauncher then offers the update; setup is re-run only as needed.

## Building locally

See the upstream project for the full build (requires your own disc for codegen). The `ci/build-game.sh` script builds from an upstream checkout using the pre-generated code committed here.

## Legal

This project contains no game assets. You must supply your own legally obtained copy of the game. Midnight Club: Los Angeles is © Rockstar Games.
