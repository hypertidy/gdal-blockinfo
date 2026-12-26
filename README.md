# gdal-blockinfo

A GDAL plugin that lists the raw blocks of rasters and multidimensional
arrays (chunks, tiles) as tables of byte references: one row per block,
with its file, offset, size and codec. The table is the input that virtual
stores (kerchunk, Icechunk, byterefs) are built from.

One of the [gdal-plugins](https://github.com/mdsumner/osgeo-upstream/tree/main/gdal-plugins) family.

Status: early (stage 1 of the
[plan](https://claude.ai/artifact/2q61MfAumPum1uUJ6V1f2P)). Commands and
columns follow the `gdal mdim get-refs` draft,
[OSGeo/gdal#14677](https://github.com/OSGeo/gdal/pull/14677).

## What works

- `gdal mdim block-info`: one row per chunk of each array, from
  `GDALMDArray::GetRawBlockInfo()`. Works for the drivers that answer it:
  Zarr (kerchunk references included), HDF5, netCDF-4 (the netCDF driver
  asks HDF5), and mdim VRT mosaics whose blocks line up with their
  sources' chunks, such as those `gdal mdim mosaic` writes. On a mosaic the
  rows carry global block coordinates and each source's path, so one
  command gives the table for a whole collection. netCDF-3 has no chunks
  and is not supported.
- `gdal raster block-info`: one row per tile of a GeoTIFF or COG, for each
  band and overview level, from the GTiff driver's `TIFF` metadata domain
  (`BLOCK_OFFSET_x_y`, `BLOCK_SIZE_x_y`). Other raster drivers are refused.

Output goes through OGR, so any vector driver holds the table (Parquet,
GPKG, CSV ...), guessed from the extension or given with
`--output-format`. With no output, CSV goes to standard output.

```sh
gdal mdim block-info plan.vrt --array /sst                 # CSV to stdout
gdal mdim block-info plan.vrt refs.parquet                 # every array, one layer each
gdal raster block-info cog.tif tiles.parquet
```

### Columns

| column | meaning |
| --- | --- |
| `band`, `level` | raster block-info only: band number, overview level (0 = full resolution) |
| `dim_0` .. `dim_{n-1}` | block coordinates, slowest dimension first (raster: `dim_0` = tile row, `dim_1` = tile column) |
| `present` | 1 if the block holds data, 0 if absent (readers use the fill value) |
| `path` | file holding the block; empty for inline or absent blocks |
| `offset`, `size` | byte range of the block in `path`; `size` alone for inline blocks |
| `info` | the driver's description of the block, `KEY=VALUE; KEY=VALUE` (compression, filters, endianness) |
| `data` | the block's bytes when the driver holds it inline; left out by drivers without binary fields (CSV) |

Layer metadata: `ARRAY_NAME`, `DATA_TYPE`, `DIM_i_NAME`, `DIM_i_SIZE`,
`DIM_i_BLOCK`, `DIM_i_CHUNKS`, and `CODEC_*` from the first present block.
Raster tables add `BAND_COUNT` and `LEVEL_i_SIZE`, `LEVEL_i_BLOCK`,
`LEVEL_i_CHUNKS` as `rows,columns`.

Paths are as the driver gives them. A path that GDAL gives relative to a
VRT is resolved against the VRT's folder when it does not exist from the
working directory.

## How it plugs in

GDAL's command containers fall back to algorithms declared in its global
algorithm registry, so the plugin declares `gdal mdim block-info` and
`gdal raster block-info` at those paths. Built-in commands take precedence:
if GDAL itself gains commands of the same names, they replace these.

Any client of GDAL algorithms reaches the commands once the plugin is on
`GDAL_DRIVER_PATH`, with no binding of its own: Python
(`gdal.Run(["mdim", "block-info"], input=..., output=...)`), and R through
gdalraster or GDAL7.

## Build

Needs GDAL 3.12 or later and a C++17 compiler.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
export GDAL_DRIVER_PATH=$PWD/build:$(gdal-config --plugindir)
gdal mdim block-info --help
```

Setting `GDAL_DRIVER_PATH` replaces GDAL's default plugin directory, so
keep that directory in the list (as above) or drivers such as netCDF,
HDF5 and Parquet disappear.

With conda-forge: `libgdal-core cmake ninja cxx-compiler` builds it; add
`libgdal-netcdf` and `libgdal-arrow-parquet` for netCDF/HDF5 input and
Parquet output.

## Next

- A per-source mode for large mosaics: open each source once and offset its
  block coordinates by its placement in the VRT. The VRT pass-through tests
  every block against every source, which is slow past a few thousand
  sources.
- `gdal driver byterefs create plan.vrt store/`: the full byterefs table
  (sources, arrays, placements, meta) as Parquet fragments and a manifest.
- A BYTEREFS driver that serves a byterefs table to GDAL's Zarr driver
  through a virtual file system, with the remap target and table version as
  open options.

## Provenance

This repository was written with Claude (an LLM), directed and reviewed by
Michael Sumner. It is not part of GDAL. GDAL's policy on AI tools (RFC 111)
means that nothing here is submitted to GDAL as it stands; any upstream work
is written separately by a person.

Apache License 2.0; see `LICENSE` and `NOTICE`.
