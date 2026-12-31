# Place Finder

A small Logos Basecamp app that finds a town or landmark inside a map region.

The map files come from the [OSM registry on Logos](https://github.com/aegonmyy/logos-osm):
each region's file is stored on Logos Storage and its checksum is recorded
on-chain, so the copy you search is the one the registry vouches for.

Place Finder is a consumer of that registry. It hosts nothing and registers
nothing; it reads regions through the `osm` module and works on the map file.

## Status

This is early work. What exists today:

| Part | State |
|---|---|
| Pick a region and see what the registry records for it (content address, checksum, version, number of hosts) | Written. **Not yet built or run in Basecamp.** |
| Map-file scanner: reads an `.osm.pbf` and pulls out named places | Written and unit-tested, including under AddressSanitizer and UBSan. **Not yet run on a real map file.** |
| Place search by name | Written and unit-tested as a function. Not yet on screen. |
| Fetch a region's map file through the `osm` module, then scan and search it in the app | Not started. |

## How it uses the `osm` module

`metadata.json` declares the dependency:

```json
"dependencies": [{ "name": "osm", "version": ">=1.9.0" }]
```

The backend (`src/place_finder_backend.cpp`) calls the module's
`invokeOpJson(op, argsJson)` with three operations so far:

| Operation | Why |
|---|---|
| `open` | start this app's own session, pointed at the public testnet registry |
| `regions` | list the fixed set of regions the registry covers |
| `lookup` | read one region's on-chain entry: content address, checksum, version |

The app opens its own session (`"session": "place_finder"`) with its own state
file and cache folder, so it does not change the settings of any other app
that uses the same module.

## Layout

```
metadata.json, flake.nix, CMakeLists.txt   module packaging (logos-module-builder)
src/place_finder.rep                       what the screen and the backend exchange
src/place_finder_backend.*                 the backend: calls into the osm module
src/qml/Main.qml                           the screen
core/pbf_places.*                          map-file scanner and place search (plain C++17)
core/tests/                                tests for the scanner
```

## Build

The app builds with [logos-module-builder](https://github.com/logos-co/logos-module-builder)
and needs Nix with flakes on Linux or macOS:

```sh
nix build .#lgx
```

Load the resulting bundle in Basecamp with the `osm` module installed.

## Test the scanner

The scanner has no dependencies, so any C++17 compiler will do:

```sh
g++ -std=c++17 -Wall -Wextra core/pbf_places.cpp core/tests/test_pbf_places.cpp -o test_pbf_places
./test_pbf_places
```

The tests build small map files in memory. They cover packed and unpacked
nodes, coordinate scaling, compressed blocks, files cut short at every byte,
corrupted bytes, cancelling a scan, and the order of search results.

## Disclosure

The author of logos-osm is a friend of mine. Place Finder is my own work,
built on the public `osm` module the same way any other app would use it.

## Licence

Dual-licensed under [MIT](LICENSE-MIT) and [Apache 2.0](LICENSE-APACHE).
