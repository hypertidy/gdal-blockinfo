// gdal raster block-info: one row per raw tile of a GeoTIFF (COG included),
// overviews included. Classic rasters have no raw block API, but the GTiff
// driver publishes BLOCK_OFFSET_x_y and BLOCK_SIZE_x_y in its "TIFF"
// metadata domain, for each band and each overview.
#include "algorithms.hpp"
#include "blockinfo_output.hpp"

#include <memory>
#include <string>
#include <vector>

#include "cpl_string.h"
#include "gdal_priv.h"
#include "gdalalgorithm_cpp.h"

namespace gdalblockinfo
{

namespace
{

class RasterBlockInfoAlgorithm final : public GDALAlgorithm
{
  public:
    RasterBlockInfoAlgorithm()
        : GDALAlgorithm(
              "block-info",
              "List the raw tiles of a GeoTIFF or COG, overviews included, "
              "as a table of byte references",
              "https://github.com/hypertidy/gdal-blockinfo")
    {
        AddArg("input", 'i', "Input GeoTIFF", &m_input)
            .SetPositional()
            .SetRequired();
        AddArg("output", 'o',
               "Output table; CSV on standard output when omitted", &m_output)
            .SetPositional();
        AddArg("band", 'b', "Band number (repeatable); all bands when omitted",
               &m_bands);
        AddArg("no-overviews", 0, "Leave out overview levels", &m_noOverviews);
        AddArg("output-format", 'f', "Output vector driver", &m_format);
        AddArg("layer-name", 'l', "Output layer name", &m_layerName)
            .SetDefault(m_layerName);
        AddLayerCreationOptionsArg(&m_layerCreationOptions);
        AddOverwriteArg(&m_overwrite);
        AddProgressArg();
    }

  protected:
    bool RunImpl(GDALProgressFunc pfnProgress, void *pProgressData) override;

  private:
    std::string m_input{};
    std::string m_output{};
    std::vector<int> m_bands{};
    bool m_noOverviews = false;
    std::string m_format{};
    std::string m_layerName = "blocks";
    std::vector<std::string> m_layerCreationOptions{};
    bool m_overwrite = false;
};

bool RasterBlockInfoAlgorithm::RunImpl(GDALProgressFunc pfnProgress,
                                       void *pProgressData)
{
    // Progress would interleave with rows written to standard output.
    if (m_output.empty())
        pfnProgress = nullptr;
    std::unique_ptr<GDALDataset> poDS(GDALDataset::Open(
        m_input.c_str(), GDAL_OF_RASTER | GDAL_OF_VERBOSE_ERROR));
    if (!poDS)
        return false;
    if (!poDS->GetDriver() || !EQUAL(poDS->GetDriverName(), "GTiff"))
    {
        ReportError(CE_Failure, CPLE_NotSupported,
                    "%s: raw tile offsets are only available from the GTiff "
                    "driver, not %s",
                    m_input.c_str(),
                    poDS->GetDriver() ? poDS->GetDriverName() : "(none)");
        return false;
    }
    std::vector<int> bands = m_bands;
    if (bands.empty())
        for (int i = 1; i <= poDS->GetRasterCount(); ++i)
            bands.push_back(i);
    for (int b : bands)
        if (b < 1 || b > poDS->GetRasterCount())
        {
            ReportError(CE_Failure, CPLE_IllegalArg, "No band %d in %s", b,
                        m_input.c_str());
            return false;
        }
    if (bands.empty())
    {
        ReportError(CE_Failure, CPLE_AppDefined, "%s has no bands",
                    m_input.c_str());
        return false;
    }

    // Codec description from the dataset's image structure metadata, the
    // same for every tile.
    std::string osInfo;
    CPLStringList aosCodec;
    for (const char *pszKey : {"COMPRESSION", "PREDICTOR", "INTERLEAVE"})
    {
        const char *pszValue =
            poDS->GetMetadataItem(pszKey, "IMAGE_STRUCTURE");
        if (pszValue)
        {
            aosCodec.SetNameValue(pszKey, pszValue);
            if (!osInfo.empty())
                osInfo += "; ";
            osInfo += std::string(pszKey) + "=" + pszValue;
        }
    }

    auto poOut = OpenOutput(*this, m_output, m_format, m_overwrite);
    if (!poOut)
        return false;
    auto poLayer = BlockLayer::Create(*this, poOut.get(), m_layerName,
                                      {"band", "level"}, 2,
                                      m_layerCreationOptions);
    if (!poLayer)
        return false;

    GDALRasterBand *poBand1 = poDS->GetRasterBand(bands[0]);
    const int nLevels = m_noOverviews ? 1 : 1 + poBand1->GetOverviewCount();
    OGRLayer *poOGRLayer = poLayer->GetLayer();
    poOGRLayer->SetMetadataItem("DATA_TYPE",
                                GDALGetDataTypeName(poBand1->GetRasterDataType()));
    poOGRLayer->SetMetadataItem("BAND_COUNT",
                                CPLSPrintf("%d", poDS->GetRasterCount()));
    poOGRLayer->SetMetadataItem("DIM_0_NAME", "y");
    poOGRLayer->SetMetadataItem("DIM_1_NAME", "x");
    SetCodecMetadata(poOGRLayer, aosCodec.List());

    const double dfTotal = static_cast<double>(bands.size()) * nLevels;
    double dfDone = 0;
    BlockRow row;
    row.extra.assign(2, 0);
    row.coords.assign(2, 0);
    row.info = osInfo;
    for (int b : bands)
    {
        GDALRasterBand *poBase = poDS->GetRasterBand(b);
        for (int level = 0; level < nLevels; ++level)
        {
            GDALRasterBand *poBand =
                level == 0 ? poBase : poBase->GetOverview(level - 1);
            if (!poBand)
                break;
            int nBlockX = 0, nBlockY = 0;
            poBand->GetBlockSize(&nBlockX, &nBlockY);
            const int nCols =
                (poBand->GetXSize() + nBlockX - 1) / nBlockX;
            const int nRows =
                (poBand->GetYSize() + nBlockY - 1) / nBlockY;
            if (b == bands[0])
            {
                poOGRLayer->SetMetadataItem(
                    CPLSPrintf("LEVEL_%d_SIZE", level),
                    CPLSPrintf("%d,%d", poBand->GetYSize(),
                               poBand->GetXSize()));
                poOGRLayer->SetMetadataItem(
                    CPLSPrintf("LEVEL_%d_BLOCK", level),
                    CPLSPrintf("%d,%d", nBlockY, nBlockX));
                poOGRLayer->SetMetadataItem(
                    CPLSPrintf("LEVEL_%d_CHUNKS", level),
                    CPLSPrintf("%d,%d", nRows, nCols));
            }
            // An external overview (.ovr) lives in its own file.
            std::string osPath = m_input;
            GDALDataset *poBandDS = poBand->GetDataset();
            if (poBandDS && poBandDS != poDS.get() &&
                poBandDS->GetDescription()[0] != '\0')
                osPath = poBandDS->GetDescription();

            row.extra[0] = b;
            row.extra[1] = level;
            for (int y = 0; y < nRows; ++y)
            {
                for (int x = 0; x < nCols; ++x)
                {
                    const char *pszOffset = poBand->GetMetadataItem(
                        CPLSPrintf("BLOCK_OFFSET_%d_%d", x, y), "TIFF");
                    const char *pszSize =
                        pszOffset ? poBand->GetMetadataItem(
                                        CPLSPrintf("BLOCK_SIZE_%d_%d", x, y),
                                        "TIFF")
                                  : nullptr;
                    row.coords[0] = static_cast<uint64_t>(y);
                    row.coords[1] = static_cast<uint64_t>(x);
                    row.present = pszOffset != nullptr;
                    row.path = row.present ? osPath : std::string();
                    row.hasOffset = row.present;
                    row.offset =
                        pszOffset ? std::strtoull(pszOffset, nullptr, 10) : 0;
                    row.hasSize = pszSize != nullptr;
                    row.size = pszSize ? std::strtoull(pszSize, nullptr, 10) : 0;
                    if (!poLayer->Write(row))
                    {
                        ReportError(CE_Failure, CPLE_AppDefined,
                                    "Cannot write a row");
                        return false;
                    }
                }
            }
            dfDone += 1;
            if (pfnProgress &&
                !pfnProgress(dfDone / dfTotal, "", pProgressData))
            {
                ReportError(CE_Failure, CPLE_UserInterrupt, "Interrupted");
                return false;
            }
        }
    }
    return poOut->Close() == CE_None;
}

}  // namespace

std::unique_ptr<GDALAlgorithm> NewRasterBlockInfoAlgorithm()
{
    return std::make_unique<RasterBlockInfoAlgorithm>();
}

}  // namespace gdalblockinfo
