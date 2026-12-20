#include "blockinfo_output.hpp"

#include <cstring>

#include "cpl_conv.h"
#include "cpl_vsi.h"
#include "gdalalgorithm_cpp.h"

namespace gdalblockinfo
{

std::unique_ptr<GDALDataset> OpenOutput(GDALAlgorithm &alg,
                                        const std::string &path,
                                        const std::string &formatIn,
                                        bool overwrite)
{
    std::string osPath = path.empty() ? "/vsistdout/" : path;
    std::string format = formatIn;
    if (path.empty())
        format = "CSV";
    if (format.empty())
    {
        const CPLStringList aosDrivers(GDALGetOutputDriversForDatasetName(
            osPath.c_str(), GDAL_OF_VECTOR, /* bSingleMatch = */ true,
            /* bEmitWarning = */ true));
        if (aosDrivers.empty())
        {
            alg.ReportError(CE_Failure, CPLE_AppDefined,
                            "Cannot guess the output format of %s: use "
                            "--output-format",
                            osPath.c_str());
            return nullptr;
        }
        format = aosDrivers[0];
    }
    auto poDriver = GetGDALDriverManager()->GetDriverByName(format.c_str());
    if (!poDriver || !poDriver->GetMetadataItem(GDAL_DCAP_VECTOR) ||
        !poDriver->GetMetadataItem(GDAL_DCAP_CREATE))
    {
        alg.ReportError(CE_Failure, CPLE_AppDefined,
                        "Driver %s cannot create vector datasets",
                        format.c_str());
        return nullptr;
    }
    if (!path.empty())
    {
        VSIStatBufL sStat;
        if (VSIStatL(osPath.c_str(), &sStat) == 0)
        {
            if (!overwrite)
            {
                alg.ReportError(CE_Failure, CPLE_AppDefined,
                                "%s already exists: use --overwrite",
                                osPath.c_str());
                return nullptr;
            }
            if (poDriver->QuietDelete(osPath.c_str()) != CE_None)
                return nullptr;
        }
    }
    std::unique_ptr<GDALDataset> poDS(poDriver->Create(
        osPath.c_str(), 0, 0, 0, GDT_Unknown, nullptr));
    if (!poDS)
        alg.ReportError(CE_Failure, CPLE_AppDefined, "Cannot create %s",
                        osPath.c_str());
    return poDS;
}

std::unique_ptr<BlockLayer>
BlockLayer::Create(GDALAlgorithm &alg, GDALDataset *poDS,
                   const std::string &name,
                   const std::vector<std::string> &extraNames, size_t nDims,
                   const std::vector<std::string> &layerCreationOptions)
{
    const CPLStringList aosLCO(layerCreationOptions);
    OGRLayer *poLayer = poDS->CreateLayer(name.c_str(), nullptr, wkbNone,
                                          aosLCO.List());
    if (!poLayer)
    {
        alg.ReportError(CE_Failure, CPLE_AppDefined,
                        "Cannot create layer %s", name.c_str());
        return nullptr;
    }
    auto AddField = [&](const char *pszName, OGRFieldType eType,
                        OGRFieldSubType eSubType = OFSTNone)
    {
        OGRFieldDefn oField(pszName, eType);
        oField.SetSubType(eSubType);
        if (poLayer->CreateField(&oField) != OGRERR_NONE)
        {
            alg.ReportError(CE_Failure, CPLE_AppDefined,
                            "Cannot create field %s", pszName);
            return false;
        }
        return true;
    };
    for (const auto &extra : extraNames)
        if (!AddField(extra.c_str(), OFTInteger))
            return nullptr;
    for (size_t i = 0; i < nDims; ++i)
        if (!AddField(CPLSPrintf("dim_%zu", i), OFTInteger64))
            return nullptr;
    if (!AddField("present", OFTInteger, OFSTBoolean) ||
        !AddField("path", OFTString) || !AddField("offset", OFTInteger64) ||
        !AddField("size", OFTInteger64) || !AddField("info", OFTString))
        return nullptr;
    // Inline chunk bytes, where the driver can hold binary fields (CSV
    // cannot; it would write them as text).
    const char *pszTypes =
        poDS->GetDriver()
            ? poDS->GetDriver()->GetMetadataItem(GDAL_DMD_CREATIONFIELDDATATYPES)
            : nullptr;
    const bool bBinary = pszTypes && strstr(pszTypes, "Binary") != nullptr;
    if (bBinary && !AddField("data", OFTBinary))
        return nullptr;

    auto poBlockLayer = std::make_unique<BlockLayer>();
    poBlockLayer->m_poLayer = poLayer;
    poBlockLayer->m_nExtra = extraNames.size();
    poBlockLayer->m_nDims = nDims;
    poBlockLayer->m_bData = bBinary;
    return poBlockLayer;
}

bool BlockLayer::Write(const BlockRow &row)
{
    OGRFeature oFeature(m_poLayer->GetLayerDefn());
    int iField = 0;
    for (size_t i = 0; i < m_nExtra; ++i)
        oFeature.SetField(iField++, static_cast<int>(row.extra[i]));
    for (size_t i = 0; i < m_nDims; ++i)
        oFeature.SetField(iField++, static_cast<GIntBig>(row.coords[i]));
    oFeature.SetField(iField++, row.present ? 1 : 0);
    if (!row.path.empty())
        oFeature.SetField(iField, row.path.c_str());
    ++iField;
    if (row.hasOffset)
        oFeature.SetField(iField, static_cast<GIntBig>(row.offset));
    ++iField;
    if (row.hasSize)
        oFeature.SetField(iField, static_cast<GIntBig>(row.size));
    ++iField;
    if (!row.info.empty())
        oFeature.SetField(iField, row.info.c_str());
    ++iField;
    if (m_bData && row.data)
        oFeature.SetField(iField, static_cast<int>(row.dataSize), row.data);
    return m_poLayer->CreateFeature(&oFeature) == OGRERR_NONE;
}

std::string JoinInfo(CSLConstList papszInfo)
{
    std::string osJoined;
    for (CSLConstList it = papszInfo; it && *it; ++it)
    {
        if (!osJoined.empty())
            osJoined += "; ";
        osJoined += *it;
    }
    return osJoined;
}

void SetCodecMetadata(OGRLayer *poLayer, CSLConstList papszInfo)
{
    for (CSLConstList it = papszInfo; it && *it; ++it)
    {
        char *pszKey = nullptr;
        const char *pszValue = CPLParseNameValue(*it, &pszKey);
        if (pszKey && pszValue)
            poLayer->SetMetadataItem(CPLSPrintf("CODEC_%s", pszKey), pszValue);
        CPLFree(pszKey);
    }
}

std::string LayerNameFromArray(const std::string &fullName)
{
    std::string name = fullName;
    while (!name.empty() && name[0] == '/')
        name.erase(0, 1);
    for (auto &c : name)
        if (c == '/')
            c = '_';
    return name.empty() ? std::string("blocks") : name;
}

std::string ResolveBlockPath(const std::string &input, const char *pszPath)
{
    if (!pszPath || !pszPath[0])
        return std::string();
    if (!CPLIsFilenameRelative(pszPath) || STARTS_WITH(pszPath, "/vsi"))
        return pszPath;
    VSIStatBufL sStat;
    if (VSIStatL(pszPath, &sStat) == 0)
        return pszPath;
    const std::string osDir = CPLGetPathSafe(input.c_str());
    if (osDir.empty())
        return pszPath;
    const std::string osCandidate =
        CPLFormFilenameSafe(osDir.c_str(), pszPath, nullptr);
    if (VSIStatL(osCandidate.c_str(), &sStat) == 0)
        return osCandidate;
    return pszPath;
}

}  // namespace gdalblockinfo
