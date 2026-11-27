// Exact pre-optimization reflected membership block, 2026-11-03.
    // second hash table and cannot alias IDs between unrelated populations.
    std::vector<std::uint8_t> inMain(population_->instances.size(),0u);
    const auto* first=population_->instances.data();
    for (const auto& s:main) inMain[static_cast<std::size_t>(s.p-first)]=1u;
    std::vector<Selected> reflectedOnly;
    for (const auto& s:reflected) if (!inMain[static_cast<std::size_t>(s.p-first)]) reflectedOnly.push_back(s);

