#!/bin/sh
# Build small fixtures with the gdal command line and check the block
# tables. Usage: roundtrip.sh WORKDIR  (GDAL_DRIVER_PATH must list the plugin)
set -eu
W=$1
rm -rf "$W" && mkdir -p "$W/a" "$W/b"
cd "$W"

# Rows of a CSV table on standard output, header left out.
rows() { tail -n +2 | grep -c . || true; }

# The commands are declared where GDAL users expect them.
gdal mdim --help | grep -q 'block-info'
gdal raster --help | grep -q 'block-info'

# COG 1000 x 700, 512 x 512 tiles: 2 x 2 at full resolution, one overview
# tile at 500 x 350.
gdal raster create --size 1000,700 --burn 3 --bbox 0,0,1000,700 \
    --crs EPSG:3857 -f GTiff base.tif
gdal raster convert --of COG base.tif cog.tif
gdal raster block-info cog.tif > cog.csv
test "$(rows < cog.csv)" -eq 5
test "$(awk -F, 'NR > 1 && $2 == 0' cog.csv | grep -c .)" -eq 4
test "$(awk -F, 'NR > 1 && $5 != 1' cog.csv | grep -c . || true)" -eq 0
grep -q 'COMPRESSION=LZW' cog.csv
test "$(gdal raster block-info --no-overviews cog.tif | rows)" -eq 4

# Every tile row points at a byte range inside the file.
size=$(wc -c < cog.tif)
awk -F, -v n="$size" 'NR > 1 && ($7 + $8 > n) { exit 1 }' cog.csv

# Non-TIFF rasters are refused.
gdal raster convert -f PNG base.tif base.png
if gdal raster block-info base.png > /dev/null 2>&1; then
    echo "PNG should be refused"; exit 1
fi

# Zarr 300 x 400 in 150 x 200 chunks: 2 x 2 rows for the data array.
gdal raster create --size 400,300 --burn 1 --bbox 0,0,400,300 \
    --crs EPSG:3857 -f GTiff a/v.tif
gdal raster create --size 400,300 --burn 2 --bbox 400,0,800,300 \
    --crs EPSG:3857 -f GTiff b/v.tif
for d in a b; do
    gdal mdim convert -f Zarr --co BLOCKSIZE=150,200 --co COMPRESS=ZLIB \
        "$d/v.tif" "$d/v.zarr"
done
gdal mdim block-info a/v.zarr --array /v > zarr.csv
test "$(rows < zarr.csv)" -eq 4
grep -q '^1,1,1,a/v.zarr/v/1.1,0,' zarr.csv
grep -q 'zlib' zarr.csv

# A mosaic VRT side by side: the global table, 2 x 4 blocks, each from the
# right source.
gdal mdim mosaic a/v.zarr b/v.zarr plan.vrt
gdal mdim block-info plan.vrt --array /v > plan.csv
test "$(rows < plan.csv)" -eq 8
grep -q '^0,1,1,a/v.zarr/v/0.1,' plan.csv
grep -q '^1,2,1,b/v.zarr/v/1.0,' plan.csv
# Paths resolve against the VRT when run from elsewhere.
(cd / && gdal mdim block-info "$W/plan.vrt" --array /v) | grep -q "$W/b/v.zarr/v/1.1"

# Arrays not asked for that the driver cannot describe are skipped; one
# asked for is an error.
gdal mdim block-info plan.vrt > all.csv
test "$(rows < all.csv)" -eq 8
if gdal mdim block-info plan.vrt --array /X > /dev/null 2>&1; then
    echo "/X has no block size in the VRT and should fail"; exit 1
fi

# netCDF-4, chunked and compressed, when the netCDF driver is there.
if gdal --formats | grep -q '^ *netCDF'; then
    gdal raster convert -f netCDF --co FORMAT=NC4C --co COMPRESS=DEFLATE \
        --co CHUNKING=YES base.tif nc4.nc
    gdal mdim block-info nc4.nc --array /Band1 > nc4.csv
    test "$(rows < nc4.csv)" -eq 700
    grep -q 'COMPRESSION=DEFLATE' nc4.csv
fi

# Parquet output with layer metadata, when the driver is there.
if gdal --formats | grep -q '^ *Parquet'; then
    gdal mdim block-info plan.vrt --array /v plan.parquet
    gdal vector info plan.parquet | grep -q 'DIM_1_CHUNKS=4'
    gdal raster block-info cog.tif cog.parquet
    gdal vector info cog.parquet | grep -q 'LEVEL_1_CHUNKS=1,1'
fi

# --overwrite is needed to replace an output.
gdal mdim block-info a/v.zarr --array /v out.gpkg
if gdal mdim block-info a/v.zarr --array /v out.gpkg > /dev/null 2>&1; then
    echo "second write without --overwrite should fail"; exit 1
fi
gdal mdim block-info a/v.zarr --array /v out.gpkg --overwrite

echo "roundtrip OK"
