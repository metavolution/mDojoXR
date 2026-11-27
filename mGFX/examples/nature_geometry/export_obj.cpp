#include "Recipe.h"

#include <charconv>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <string_view>

namespace {
template<class T> bool number(std::string_view s, T& result) {
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), result);
    return error == std::errc{} && end == s.data() + s.size();
}
}

int main(int argc, char** argv) {
    nature_example::Recipe recipe;
    if ((argc != 2 && argc != 4) ||
        (argc == 4 && (!number(argv[2], recipe.seed) || !number(argv[3], recipe.variant) ||
                       recipe.variant < 0 || recipe.variant > 2))) {
        std::cerr << "usage: nature_export_obj OUTPUT.obj [SEED VARIANT(0..2)]\n";
        return 2;
    }
    const auto mesh = nature_example::build(recipe);
    std::ofstream out(argv[1]);
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<float>::max_digits10)
        << "# epi_nature_geometry boulder seed=" << recipe.seed
        << " variant=" << recipe.variant << "\n"
        << "# Y up; metres; source indexed triangles; vertex RGB is linear\n"
        << "o boulder\n";
    // OBJ's commonly supported vertex-colour extension carries linear RGB.
    for (const auto& v : mesh.vertices)
        out << "v " << v.p.x << ' ' << v.p.y << ' ' << v.p.z << ' '
            << v.c.x << ' ' << v.c.y << ' ' << v.c.z << '\n';
    for (const auto& v : mesh.vertices) out << "vt " << v.uv.x << ' ' << v.uv.y << '\n';
    for (const auto& v : mesh.vertices) out << "vn " << v.n.x << ' ' << v.n.y << ' ' << v.n.z << '\n';
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        out << 'f';
        for (int j = 0; j < 3; ++j) {
            const auto index = mesh.indices[i + j] + 1; // OBJ is one-based.
            out << ' ' << index << '/' << index << '/' << index;
        }
        out << '\n';
    }
    out.close();
    if (!out) { std::cerr << "could not write OBJ: " << argv[1] << '\n'; return 1; }
    std::cout << "wrote " << mesh.vertices.size() << " vertices and "
              << mesh.triangleCount() << " triangles to " << argv[1] << '\n';
}
