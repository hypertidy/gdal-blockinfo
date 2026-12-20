// gdal mdim block-info: one row per raw block (chunk) of each array, from
// GDALMDArray::GetRawBlockInfo(). The columns and layer metadata follow the
// gdal mdim get-refs draft (OSGeo/gdal#14677).
#include "algorithms.hpp"
#include "blockinfo_output.hpp"

#include <functional>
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

void CollectArrays(const std::shared_ptr<GDALGroup> &poGroup,
                   std::vector<std::string> &names)
{
    for (const auto &name : poGroup->GetMDArrayNames())
    {
        auto poArray = poGroup->OpenMDArray(name);
        if (poArray)
            names.push_back(poArray->GetFullName());
    }
    for (const auto &name : poGroup->GetGroupNames())
    {
        auto poSub = poGroup->OpenGroup(name);
        if (poSub)
            CollectArrays(poSub, names);
    }
}

std::string DataTypeName(const GDALExtendedDataType &dt)
{
    switch (dt.GetClass())
    {
        case GEDTC_NUMERIC:
            return GDALGetDataTypeName(dt.GetNumericDataType());
        case GEDTC_STRING:
            return "String";
        case GEDTC_COMPOUND:
            return "Compound";
    }
    return "Unknown";
}

class MdimBlockInfoAlgorithm final : public GDALAlgorithm
{
  public:
    MdimBlockInfoAlgorithm()
        : GDALAlgorithm(
              "block-info",
              "List the raw blocks (chunks) of multidimensional arrays as a "
              "table of byte references",
              "https://github.com/hypertidy/gdal-blockinfo")
    {
        AddArg("input", 'i', "Input multidimensional dataset", &m_input)
            .SetPositional()
            .SetRequired();
        AddArg("output", 'o',
               "Output table (one layer per array); CSV on standard output "
               "when omitted",
               &m_output)
            .SetPositional();
        AddArg("array", 0,
               "Full name of an array (repeatable); all arrays when omitted",
               &m_arrays);
        AddArg("output-format", 'f', "Output vector driver", &m_format);
        AddArg("input-format", 0, "Input driver(s) allowed (repeatable)",
               &m_inputFormats);
        AddArg("open-option", 0, "Input open option(s) (KEY=VALUE)",
               &m_openOptions);
        AddLayerCreationOptionsArg(&m_layerCreationOptions);
        AddOverwriteArg(&m_overwrite);
        AddProgressArg();
    }

  protected:
    bool RunImpl(GDALProgressFunc pfnProgress, void *pProgressData) override;

  private:
    bool WriteArray(GDALDataset *poOut, const std::shared_ptr<GDALMDArray> &poArray,
                    bool bExplicit, GDALProgressFunc pfnProgress,
                    void *pProgressData);

    std::string m_input{};
    std::string m_output{};
    std::vector<std::string> m_arrays{};
    std::string m_format{};
    std::vector<std::string> m_inputFormats{};
    std::vector<std::string> m_openOptions{};
    std::vector<std::string> m_layerCreationOptions{};
    bool m_overwrite = false;
};

bool MdimBlockInfoAlgorithm::RunImpl(GDALProgressFunc pfnProgress,
                                     void *pProgressData)
{
    // Progress would interleave with rows written to standard output.
    if (m_output.empty())
        pfnProgress = nullptr;
    const CPLStringList aosDrivers(m_inputFormats);
    const CPLStringList aosOpenOptions(m_openOptions);
    std::unique_ptr<GDALDataset> poDS(GDALDataset::Open(
        m_input.c_str(), GDAL_OF_MULTIDIM_RASTER | GDAL_OF_VERBOSE_ERROR,
        aosDrivers.empty() ? nullptr : aosDrivers.List(),
        aosOpenOptions.List()));
    if (!poDS)
        return false;
    auto poRG = poDS->GetRootGroup();
    if (!poRG)
    {
        ReportError(CE_Failure, CPLE_AppDefined, "%s has no root group",
                    m_input.c_str());
        return false;
    }

    const bool bExplicit = !m_arrays.empty();
    std::vector<std::string> names = m_arrays;
    if (!bExplicit)
        CollectArrays(poRG, names);
    std::vector<std::shared_ptr<GDALMDArray>> arrays;
    for (const auto &name : names)
    {
        auto poArray = poRG->OpenMDArrayFromFullname(name);
        if (!poArray)
            poArray = poRG->OpenMDArray(name);
        if (!poArray)
        {
            ReportError(CE_Failure, CPLE_AppDefined, "No array %s in %s",
                        name.c_str(), m_input.c_str());
            return false;
        }
        arrays.push_back(std::move(poArray));
    }

    auto poOut = OpenOutput(*this, m_output, m_format, m_overwrite);
    if (!poOut)
        return false;

    for (size_t i = 0; i < arrays.size(); ++i)
    {
        std::unique_ptr<void, decltype(&GDALDestroyScaledProgress)> pScaled(
            GDALCreateScaledProgress(
                static_cast<double>(i) / arrays.size(),
                static_cast<double>(i + 1) / arrays.size(), pfnProgress,
                pProgressData),
            GDALDestroyScaledProgress);
        if (!WriteArray(poOut.get(), arrays[i], bExplicit,
                        pScaled ? GDALScaledProgress : nullptr, pScaled.get()))
            return false;
    }
    if (poOut->Close() != CE_None)
        return false;
    if (pfnProgress)
        pfnProgress(1.0, "", pProgressData);
    return true;
}

bool MdimBlockInfoAlgorithm::WriteArray(
    GDALDataset *poOut, const std::shared_ptr<GDALMDArray> &poArray,
    bool bExplicit, GDALProgressFunc pfnProgress, void *pProgressData)
{
    const auto dims = poArray->GetDimensions();
    const size_t nDims = dims.size();
    auto anBlock = poArray->GetBlockSize();
    std::vector<uint64_t> anCount(nDims);
    uint64_t nTotal = 1;
    for (size_t i = 0; i < nDims; ++i)
    {
        const uint64_t nSize = dims[i]->GetSize();
        const uint64_t nBlock = anBlock[i] ? anBlock[i] : nSize;
        anCount[i] = nBlock ? (nSize + nBlock - 1) / nBlock : 0;
        nTotal *= anCount[i];
    }

    BlockRow row;
    row.coords.assign(nDims, 0);
    GDALMDArrayRawBlockInfo info;

    // Check that the driver answers before creating a layer, so that arrays
    // it cannot describe (contiguous variables in some drivers, VRT arrays
    // without a block size) are skipped when they were not asked for.
    if (nTotal > 0)
    {
        bool bOK;
        if (bExplicit)
        {
            bOK = poArray->GetRawBlockInfo(row.coords.data(), info);
        }
        else
        {
            CPLErrorStateBackuper oBackuper(CPLQuietErrorHandler);
            bOK = poArray->GetRawBlockInfo(row.coords.data(), info);
        }
        if (!bOK)
        {
            if (bExplicit)
            {
                ReportError(CE_Failure, CPLE_AppDefined,
                            "%s: the driver gives no raw block information",
                            poArray->GetFullName().c_str());
                return false;
            }
            CPLDebug("BLOCKINFO", "Skipping %s: no raw block information",
                     poArray->GetFullName().c_str());
            return true;
        }
    }

    auto poLayer =
        BlockLayer::Create(*this, poOut, LayerNameFromArray(poArray->GetFullName()),
                           {}, nDims, m_layerCreationOptions);
    if (!poLayer)
        return false;
    OGRLayer *poOGRLayer = poLayer->GetLayer();
    poOGRLayer->SetMetadataItem("ARRAY_NAME", poArray->GetFullName().c_str());
    poOGRLayer->SetMetadataItem("DATA_TYPE",
                                DataTypeName(poArray->GetDataType()).c_str());
    for (size_t i = 0; i < nDims; ++i)
    {
        poOGRLayer->SetMetadataItem(CPLSPrintf("DIM_%zu_NAME", i),
                                    dims[i]->GetName().c_str());
        poOGRLayer->SetMetadataItem(
            CPLSPrintf("DIM_%zu_SIZE", i),
            CPLSPrintf(CPL_FRMT_GUIB,
                       static_cast<GUIntBig>(dims[i]->GetSize())));
        poOGRLayer->SetMetadataItem(
            CPLSPrintf("DIM_%zu_BLOCK", i),
            CPLSPrintf(CPL_FRMT_GUIB, static_cast<GUIntBig>(anBlock[i])));
        poOGRLayer->SetMetadataItem(
            CPLSPrintf("DIM_%zu_CHUNKS", i),
            CPLSPrintf(CPL_FRMT_GUIB, static_cast<GUIntBig>(anCount[i])));
    }

    bool bCodecWritten = false;
    const uint64_t nProgressStep = std::max<uint64_t>(1, nTotal / 100);
    for (uint64_t iBlock = 0; iBlock < nTotal; ++iBlock)
    {
        // Row-major: the last dimension varies fastest.
        uint64_t nRest = iBlock;
        for (size_t i = nDims; i > 0; --i)
        {
            row.coords[i - 1] = nRest % anCount[i - 1];
            nRest /= anCount[i - 1];
        }
        if (iBlock > 0 && !poArray->GetRawBlockInfo(row.coords.data(), info))
        {
            ReportError(CE_Failure, CPLE_AppDefined,
                        "%s: GetRawBlockInfo() failed at block " CPL_FRMT_GUIB,
                        poArray->GetFullName().c_str(),
                        static_cast<GUIntBig>(iBlock));
            return false;
        }

        // Three states: present and referenced, present and inline, absent.
        row.present = info.pszFilename || info.pabyInlineData;
        row.path = ResolveBlockPath(m_input, info.pszFilename);
        row.hasOffset = info.pszFilename != nullptr;
        row.offset = info.nOffset;
        row.hasSize = row.present;
        row.size = info.nSize;
        row.info = JoinInfo(info.papszInfo);
        row.data = info.pabyInlineData;
        row.dataSize = info.pabyInlineData ? static_cast<size_t>(info.nSize) : 0;

        if (!bCodecWritten && info.pszFilename && info.papszInfo)
        {
            SetCodecMetadata(poOGRLayer, info.papszInfo);
            bCodecWritten = true;
        }

        if (!poLayer->Write(row))
        {
            ReportError(CE_Failure, CPLE_AppDefined,
                        "Cannot write the row of block " CPL_FRMT_GUIB,
                        static_cast<GUIntBig>(iBlock));
            return false;
        }
        if (pfnProgress && iBlock % nProgressStep == 0 &&
            !pfnProgress(static_cast<double>(iBlock) / nTotal, "",
                         pProgressData))
        {
            ReportError(CE_Failure, CPLE_UserInterrupt, "Interrupted");
            return false;
        }
    }
    return true;
}

}  // namespace

std::unique_ptr<GDALAlgorithm> NewMdimBlockInfoAlgorithm()
{
    return std::make_unique<MdimBlockInfoAlgorithm>();
}

}  // namespace gdalblockinfo
