<!-- SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Contributing

These rules hold in every LG Aquatic Life repository (lgal-doser, lgal-core, lgal-brand, lgal-ha and
the devices to come), for people and AI assistants alike; `CLAUDE.md` gives them to every Claude
Code session. The shared part is the same in all repositories: change it in all of them at once.

## Commits

- One commit per feature or fix; every commit builds and passes the tests on its own.
- Translations come in commits of their own, after the English commit: the languages of the web
  UI, `README.de.md`, `docs/de/` and every other German file.
- Code, comments, commit messages and documentation are in English; German only in the
  translations.
- A commit message has a short subject in the imperative ("Add …", "Fix …", "Translate …") and a
  body that says why.
- A correction to a commit goes into that commit (`git commit --fixup`, then
  `git rebase --autosquash`); rewritten commits keep their dates
  (`--committer-date-is-author-date`).
- Every file starts with its SPDX header. Never commit a secret: the manufacturer secret
  (`factory.secret`), passwords, keys or tokens.
- A change a user notices gets its line in `CHANGELOG.md`, in the same commit.

## Submodules and pushing

- `brand/` and `components/lgal_core/` are repositories of their own: commit and push a change
  there first, then commit the new submodule pointer in the device repository.
- Push order: brand, core, the device; a release tag last.

## Builds and CI

- Only Debian images (`debian:trixie`), locally and in CI. GitHub's runners are Ubuntu machines,
  so every job runs in a Debian container, and ESP-IDF is installed there by the action of the
  core (`.github/actions/esp-idf`) instead of coming from the Ubuntu-based `espressif/idf` image.
- New logic without ESP-IDF calls gets host tests; a new parser of input from outside the device
  gets a fuzz target.

## Content

- Nothing device-specific in the core or the brand repository: a device hands its values to the
  core through Kconfig and hooks.
- No order or delivery status of hardware in the repositories; what is designed or built is
  fine.
- If something is unclear, ask instead of guessing.

## In this repository

- The hardware (pins, drivers, board versions) is described in `CLAUDE.md` and is fixed.
- The name is "LGAL Doser", two words without a hyphen (host names, file names and formats
  excepted); the board ID is `d5v1`, the header of the web UI says "LGAL Doser 5".
- The REST API and MQTT offer what the web UI offers in the pro view and the engineering area, no
  more: other parameters are refused with 400 `invalid_param`.
- A release starts as a release candidate (`vX.Y.Z-rc.N`) and becomes final after a test on the
  hardware.
