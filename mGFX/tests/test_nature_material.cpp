#include "mgfx/nature/ProceduralMaterial.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

int main() try {
    using namespace mgfx::nature;
    SurfaceMaterialRecipe rock;
    if (rock.generatorVersion!=4 || !supportsMaterialGeneratorVersion(3) ||
        !supportsMaterialGeneratorVersion(4) || supportsMaterialGeneratorVersion(2) ||
        supportsMaterialGeneratorVersion(5)) return 7;
    rock.family = MaterialFamily::Rock;
    rock.seed = 42;
    rock.hue = 0.1f;
    if (!validateMaterialRecipe(rock).empty()) return 1;
    const auto medium=materialGeneratePush(rock,512), high=materialGeneratePush(rock,1024);
    if (medium.seed!=high.seed || medium.family!=2 || high.family!=2 ||
        medium.tileMeters!=high.tileMeters || medium.grainMeters!=high.grainMeters ||
        medium.hue!=high.hue || medium.extent!=512 || high.extent!=1024) return 2;
    if (estimatedMaterialBytes(512)!=4194300 || estimatedMaterialBytes(1024)!=16777212 ||
        estimatedMaterialBytes(256)!=0) return 3;
    const auto mediumFootprint=materialBakeFootprint(512), highFootprint=materialBakeFootprint(1024);
    const auto unsupportedFootprint=materialBakeFootprint(256);
    if (mediumFootprint.outputBytes!=4194300 || mediumFootprint.scratchBytes!=9787728 ||
        mediumFootprint.totalBytes!=13982028 || highFootprint.outputBytes!=16777212 ||
        highFootprint.scratchBytes!=39147856 || highFootprint.totalBytes!=55925068 ||
        unsupportedFootprint.outputBytes || unsupportedFootprint.scratchBytes || unsupportedFootprint.totalBytes ||
        mediumFootprint.fits(mediumFootprint.totalBytes-1) || !mediumFootprint.fits(mediumFootprint.totalBytes) ||
        unsupportedFootprint.fits(UINT64_MAX))
        return 10;
    rock.generatorVersion = 3;
    if (!validateMaterialRecipe(rock).empty()) return 8;
    const auto legacy=materialGeneratePush(rock,512);
    if (legacy.seed!=medium.seed || legacy.family!=medium.family ||
        legacy.tileMeters!=medium.tileMeters || legacy.grainMeters!=medium.grainMeters ||
        legacy.hue!=medium.hue) return 9;
    rock.generatorVersion = 5;
    if (validateMaterialRecipe(rock).empty()) return 4;
    bool rejected=false;
    try { (void)materialGeneratePush(rock,512); } catch (const std::invalid_argument&) { rejected=true; }
    if (!rejected) return 5;
    rock.generatorVersion = 3;
    rock.grainMeters = std::numeric_limits<float>::quiet_NaN();
    if (validateMaterialRecipe(rock).empty()) return 6;
    SurfaceMaterialRecipe brick;
    brick.family = MaterialFamily::BrickWall;
    brick.brickAspect = 2.5f;
    brick.petrify = 0.65f;
    brick.corrosion = 0.4f;
    brick.damageUvX = 0.3f;
    brick.damageUvY = 0.7f;
    if (!validateMaterialRecipe(brick).empty()) return 11;
    const auto brickPush = materialGeneratePush(brick, 512);
    if (brickPush.family != 7) return 12;
    brick.petrify = 1.2f;
    if (validateMaterialRecipe(brick).empty()) return 13;
    brick.petrify = 0.5f;
    brick.corrosion = -0.1f;
    if (validateMaterialRecipe(brick).empty()) return 14;
    brick.corrosion = 0.5f;
    brick.brickAspect = 0.2f;
    if (validateMaterialRecipe(brick).empty()) return 15;
    brick.brickAspect = 2.5f;
    SurfaceMaterialRecipe brickCopy = brick;
    if (!(brickCopy == brick) || (brickCopy != brick)) return 16;
    brickCopy.petrify = 0.75f;
    if (brickCopy == brick) return 17;
    std::cout << "native-free nature material recipe contracts passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
