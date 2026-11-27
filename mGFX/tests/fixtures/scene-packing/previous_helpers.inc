// Exact pre-optimization layer helpers, independent of current source.
bool isBankStyleGrass(IslandPopulationLayer l) {
    return l==IslandPopulationLayer::BankGrass || l==IslandPopulationLayer::EmergentGrass;
}
bool isGrass(IslandPopulationLayer l) {
    return l==IslandPopulationLayer::MeadowGrass || isBankStyleGrass(l);
}
bool hasDetailVariants(IslandPopulationLayer l) {
    return isGrass(l) || l == IslandPopulationLayer::Rock || l == IslandPopulationLayer::Shrub;
}
