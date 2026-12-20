// Declares "gdal mdim block-info" and "gdal raster block-info". GDAL's
// command containers fall back to algorithms declared in the global
// registry, and built-in commands take precedence, so an upstream command
// of the same name would replace these without any change for users.
#include "algorithms.hpp"

#include "gdal_priv.h"
#include "gdalalgorithm_cpp.h"

extern "C" void CPL_DLL GDALRegisterMe();
extern "C" void CPL_DLL GDALRegister_BLOCKINFO();

void GDALRegisterMe()
{
    if (!GDAL_CHECK_VERSION("BLOCKINFO plugin"))
        return;
    auto &registry = GDALGlobalAlgorithmRegistry::GetSingleton();
    if (!registry.HasDeclaredSubAlgorithm({"mdim", "block-info"}))
        registry.DeclareAlgorithm({"mdim", "block-info"},
                                  gdalblockinfo::NewMdimBlockInfoAlgorithm);
    if (!registry.HasDeclaredSubAlgorithm({"raster", "block-info"}))
        registry.DeclareAlgorithm({"raster", "block-info"},
                                  gdalblockinfo::NewRasterBlockInfoAlgorithm);
}

// GDAL looks for GDALRegister_<NAME> before GDALRegisterMe. Without it the
// failed lookup leaves an error behind, which Python raises under
// gdal.UseExceptions().
void GDALRegister_BLOCKINFO()
{
    GDALRegisterMe();
}
