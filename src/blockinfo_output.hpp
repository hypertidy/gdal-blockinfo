// Output tables of raw blocks: one layer per array (or per raster), one row
// per block, written through OGR so any vector driver can hold it.
#ifndef GDAL_BLOCKINFO_OUTPUT_HPP
#define GDAL_BLOCKINFO_OUTPUT_HPP

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gdal_priv.h"
#include "ogrsf_frmts.h"

class GDALAlgorithm;

namespace gdalblockinfo
{

// Opens the output dataset. An empty path writes CSV to standard output.
// An empty format is guessed from the file extension.
std::unique_ptr<GDALDataset>
OpenOutput(GDALAlgorithm &alg, const std::string &path,
           const std::string &format, bool overwrite);

// One row of a block table.
struct BlockRow
{
    std::vector<int64_t> extra{};   // leading integer columns (band, level)
    std::vector<uint64_t> coords{}; // dim_0 .. dim_{n-1}
    bool present = false;
    std::string path{};  // empty: no path (inline or absent)
    bool hasOffset = false;
    uint64_t offset = 0;
    bool hasSize = false;
    uint64_t size = 0;
    std::string info{};
    const GByte *data = nullptr;
    size_t dataSize = 0;
};

class BlockLayer
{
  public:
    // Creates the layer: extra integer columns, then dim_0 .. dim_{n-1},
    // present, path, offset, size, info, and data (inline bytes) when the
    // driver can hold binary fields.
    static std::unique_ptr<BlockLayer>
    Create(GDALAlgorithm &alg, GDALDataset *poDS, const std::string &name,
           const std::vector<std::string> &extraNames, size_t nDims,
           const std::vector<std::string> &layerCreationOptions);

    OGRLayer *GetLayer()
    {
        return m_poLayer;
    }

    bool Write(const BlockRow &row);

  private:
    OGRLayer *m_poLayer = nullptr;
    size_t m_nExtra = 0;
    size_t m_nDims = 0;
    bool m_bData = false;
};

// Joins GDALMDArrayRawBlockInfo::papszInfo the way gdal mdim get-refs did:
// "KEY=VALUE; KEY=VALUE".
std::string JoinInfo(CSLConstList papszInfo);

// Copies KEY=VALUE items to layer metadata as CODEC_KEY.
void SetCodecMetadata(OGRLayer *poLayer, CSLConstList papszInfo);

// A layer name made from an array full name: "/group/sst" -> "group_sst".
std::string LayerNameFromArray(const std::string &fullName);

// Resolves a block path that GDAL returned relative to the input dataset
// (as the VRT driver does for its sources) when it does not resolve from
// the working directory.
std::string ResolveBlockPath(const std::string &input, const char *pszPath);

}  // namespace gdalblockinfo

#endif
