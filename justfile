set shell := ["bash", "-euo", "pipefail", "-c"]

# windows powershell 5.1 ships everywhere, so recipes avoid pwsh-only syntax
set windows-shell := ["powershell.exe", "-NoLogo", "-NoProfile", "-Command"]

python := if os() == "windows" { "python" } else { "python3" }

# list recipes
default:
    @just --list --unsorted

# typecheck and ownership
check:
    cargo check --locked --all-targets

# run the rust tests, extra args go to cargo test (e.g. just test emoji)
test *args:
    cargo test --locked {{ args }}

# lint like CI does
lint:
    cargo fmt --check
    cargo clippy --locked --all-targets --all-features -- -D warnings

# apply lint and formatting fixes
fix:
    cargo clippy --locked --all-targets --all-features --fix --allow-dirty --allow-staged
    cargo fmt

# run benchmarks, extra args go to the test binary
bench *args:
    cargo test --locked --release bench_search -- --ignored --nocapture --test-threads=1 {{ args }}

# install bridge dependencies from the lockfile
bridge-install:
    bun install --cwd bridge --frozen-lockfile --ignore-scripts

# typecheck the bridge
[working-directory("bridge")]
bridge-check: bridge-install
    bun run typecheck

# run the bridge tests
[working-directory("bridge")]
bridge-test: bridge-install
    bun test

# everything the release workflow checks
ci: check test lint bridge-check bridge-test

# dev build of the binary
build *args:
    cargo build --locked {{ args }}

# optimized build, same flags as the mac app
build-release:
    cargo build --release --locked

# build dist/Cuebar.app
[macos]
app:
    ./scripts/macos/app.sh

# build and open the app
[macos]
run: app
    open dist/Cuebar.app

# build and run the binary
[linux]
[windows]
run: bridge-install
    cargo run --locked

# force kill the app and its helpers, wherever it runs from
[macos]
stop:
    pkill -9 -f "(Cuebar|Bloodcast)[.]app/Contents/MacOS/|/runtime/[0-9a-f]{64}/Bridge " || [[ $? -eq 1 ]]

# force kill the app and its bridge
[linux]
stop:
    pkill -9 -x cuebar || [[ $? -eq 1 ]]
    pkill -9 -f "bridge/bridge[.]ts" || [[ $? -eq 1 ]]

# force kill the app and its bridge
[windows]
stop:
    Get-Process | Where-Object { $_.ProcessName -eq 'cuebar' } | Stop-Process -Force
    Get-CimInstance Win32_Process | Where-Object { $_.Name -eq 'bun.exe' -and $_.CommandLine -match 'bridge[\\/]bridge\.ts' } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }

# build the app and copy it to /Applications
[macos]
install: app
    -osascript -e 'quit app id "dk.bloodcast.launcher"'
    ditto dist/Cuebar.app /Applications/Cuebar.app

# release origin/main from ci, nextver picks the version and the workflow signs and publishes it
[unix]
release:
    #!/usr/bin/env bash
    set -euo pipefail
    git fetch --quiet origin main
    [[ "$(git rev-parse HEAD)" == "$(git rev-parse origin/main)" ]] || { echo "the release builds origin/main, so push or pull main first" >&2; exit 1; }
    gh workflow run release.yml --ref main -f publish=true
    echo "started, follow it with: gh run watch \$(gh run list --workflow release.yml --limit 1 --json databaseId --jq '.[0].databaseId')"

# the same release built on this mac, needs the signing env (see docs/development.md)
[macos]
release-local:
    ./scripts/macos/release.sh

# python writes the file itself (utf-8, lf) since shell redirects differ per platform
[private]
generate name:
    {{ python }} -c "import os, runpy, sys; sys.stdout = open('data/{{ name }}.txt.tmp', 'w', encoding='utf-8', newline='\n'); runpy.run_path('scripts/{{ name }}.py', run_name='__main__'); sys.stdout.close(); os.replace('data/{{ name }}.txt.tmp', 'data/{{ name }}.txt')"

# regenerate data/emoji.txt from unicode and CLDR
emoji: (generate "emoji")

# regenerate data/places.txt from geonames and ourairports
places: (generate "places")

# regenerate all generated data
data: emoji places

# remove build output
[unix]
clean:
    cargo clean
    rm -rf dist cuebar

# remove build output
[windows]
clean:
    cargo clean
    foreach ($path in 'dist', 'cuebar.exe') { if (Test-Path $path) { Remove-Item -Recurse -Force $path } }
