#ifndef GDAL_BLOCKINFO_ALGORITHMS_HPP
#define GDAL_BLOCKINFO_ALGORITHMS_HPP

#include <memory>

class GDALAlgorithm;

namespace gdalblockinfo
{

std::unique_ptr<GDALAlgorithm> NewMdimBlockInfoAlgorithm();
std::unique_ptr<GDALAlgorithm> NewRasterBlockInfoAlgorithm();

}  // namespace gdalblockinfo

#endif
