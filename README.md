# Place Finder

A small Logos Basecamp app that finds a town or landmark inside a map region.

The map files come from the [OSM registry on Logos](https://github.com/aegonmyy/logos-osm):
each region's file is stored on Logos Storage and its checksum is recorded
on-chain, so the copy you search is the one the registry vouches for.

Place Finder is a consumer of that registry. It hosts nothing and registers
nothing; it reads regions through the `osm` module and works on the map file.

## Status

| Part | State |
|---|---|
| Pick a region and see what the registry records for it (content address, checksum, version, number of hosts) | Builds into a Basecamp bundle in CI. **Not yet run in Basecamp.** |
| Get a region's map file through the `osm` module, with download progress and cancel | Builds in CI. **Not yet run in Basecamp.** |
| Map-file scanner: reads an `.osm.pbf` and pulls out named places | Unit-tested, including under AddressSanitizer and UBSan, and run on a real Geofabrik file in CI. |
| Place search by name, on screen | Search order is unit-tested. The screen builds in CI. **Not yet run in Basecamp.** |

"Not yet run in Basecamp" means what it says: the code compiles against the
`osm` module's interface and is bundled, but nobody has opened the app and
clicked through it yet. Expect rough edges there first.

## Using it

1. Pick a region from the list. The app asks the registry and shows whether a
   verified copy exists on Logos.
2. Press **Get this map and search it**. The `osm` module fetches the file
   (from Logos Storage, or from Geofabrik if no storage node answers) and
   refuses it unless it matches the checksum recorded on-chain. A file already
   on this machine with that checksum is used as it is.
3. The app reads the places out of the file, then shows a search box. Type a
   name; results list the kind of place and its coordinates.

Regions nobody hosts on Logos yet cannot be searched: there is no checksum
on-chain to verify a file against.

## How it uses the `osm` module

`metadata.json` declares the dependency:

```json
"dependencies": [{ "name": "osm", "version": ">=1.9.0" }]
```

The backend (`src/place_finder_backend.cpp`) calls the module's
`invokeOpJson(op, argsJson)` with these operations:

| Operation | Why |
|---|---|
| `open` | start this app's own session, pointed at the public testnet registry |
| `regions` | list the fixed set of regions the registry covers |
| `lookup` | read one region's on-chain entry: content address, checksum, version |
| `catalog` | see whether a map file with that checksum is already on this machine |
| `fetch` (as a job) | get the map file by its content address, verified against the checksum |
| `job_status`, `cancel_job` | follow the download, or stop it |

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
tools/pf_scan.cpp                          run the scanner on any .osm.pbf from a terminal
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

To try it on a real map file (needs zlib):

```sh
g++ -std=c++17 -O2 core/pbf_places.cpp tools/pf_scan.cpp -lz -o pf_scan
./pf_scan monaco-latest.osm.pbf monte
```

## Disclosure

The author of logos-osm is a friend of mine. Place Finder is my own work,
built on the public `osm` module the same way any other app would use it.

## Licence

Dual-licensed under [MIT](LICENSE-MIT) and [Apache 2.0](LICENSE-APACHE).
