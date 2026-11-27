#include "mgfx/RenderQuality.h"
#include "mgfx/PostEffectCatalog.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mgfx;
namespace fs = std::filesystem;

#define CHECK(expr) do { if (!(expr)) { std::cerr << __FILE__ << ':' << __LINE__ << ": " << #expr << '\n'; std::abort(); } } while (false)

bool equal(const RenderQuality& a, const RenderQuality& b) {
    return
#include "quality_fields.inc"
    ;
}

void writeFile(const fs::path& path, const std::string& content) {
    std::ofstream stream(path, std::ios::binary);
    CHECK(stream.is_open());
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    CHECK(stream.good());
}

RenderQualityParseResult argvParse(RenderQuality& q, const std::vector<std::string>& args) {
    std::vector<const char*> values;
    for (const auto& arg : args) values.push_back(arg.c_str());
    return q.parseFromArgvDetailed(static_cast<int>(values.size()), values.data());
}

void checkFileError(const fs::path& path, const std::string& content,
                    RenderQualityParseError error, std::size_t line,
                    const std::string& key, const std::string& value) {
    writeFile(path, content);
    auto q = RenderQuality::high();
    q.harmonicFieldEnabled = true; // Also retain state which the CLI cannot enable.
    auto before = q;
    auto result = q.loadFromFileDetailed(path.string().c_str());
    CHECK(!result.success);
    CHECK(result.diagnostic.error == error);
    CHECK(result.diagnostic.source == path.string());
    CHECK(result.diagnostic.lineNumber == line);
    CHECK(result.diagnostic.key == key);
    CHECK(result.diagnostic.value == value);
    CHECK(!result.diagnostic.message.empty());
    CHECK(equal(q, before));
    CHECK(!q.loadFromFile(path.string().c_str()));
    CHECK(equal(q, before));
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const fs::path dir = argv[1];
    const auto file = dir / "settings.conf";
    const auto second = dir / "second.conf";
    const auto missing = dir / "missing.conf";

    checkFileError(file, "# comment\nbloom=false\nunknown-option=on\nshadows=false\n", RenderQualityParseError::UnknownKey, 3, "unknown-option", "on");
    checkFileError(file, "bloom=false\nshadows=\n", RenderQualityParseError::InvalidValue, 2, "shadows", "");
    checkFileError(file, "bloom=false\nshadows=maybe\nunknown=1\n", RenderQualityParseError::InvalidValue, 2, "shadows", "maybe");
    checkFileError(file, "bloom=false\nmotion-blur=true\n", RenderQualityParseError::ProhibitedOption, 2, "motion-blur", "true");
    for (const std::string key : {"shadow-map-size", "bloom-mip-count", "direct-msaa", "composite-msaa"}) {
        for (const std::string value : {"", "1junk", "-1", "+1", "99999999999999999999999999999999999"}) {
            checkFileError(file, "bloom=false\n" + key + "=" + value + "\n", RenderQualityParseError::InvalidValue, 2, key, value);
            auto q = RenderQuality::high();
            auto before = q;
            auto result = argvParse(q, {"test", "--no-bloom", "--" + key + "=" + value});
            CHECK(!result.success && result.diagnostic.error == RenderQualityParseError::InvalidValue);
            CHECK(result.diagnostic.argvIndex == 2 && result.diagnostic.key == key && result.diagnostic.value == value);
            CHECK(equal(q, before));
        }
    }
    for (const auto& [key, value] : std::vector<std::pair<std::string, std::string>>{
            {"quality", "high"}, {"ao-mode", "depth"}, {"shadow-filter", "pcf9"},
            {"presentation", "direct"}, {"render-mode", "uniform"}}) {
        std::string invalid = value + std::string("\0junk", 5);
        checkFileError(file, key + "=" + invalid + "\n", RenderQualityParseError::InvalidValue, 1, key, invalid);
        checkFileError(file, key + "=" + value + "junk\n", RenderQualityParseError::InvalidValue, 1, key, value + "junk");
    }

    writeFile(file, " # comment\n\nshadows # bare boolean\nbloom = false # trailing comment\nno-motion-blur\n");
    auto q = RenderQuality::basic();
    auto result = q.loadFromFileDetailed(file.string().c_str());
    CHECK(result.success && q.shadowsEnabled && !q.bloomEnabled && !q.motionBlurEnabled);
    writeFile(file, "# empty config\n\n");
    auto before = q;
    CHECK(q.loadFromFileDetailed(file.string().c_str()).success && equal(q, before));
    CHECK(q.loadFromFile(file.string().c_str()) && equal(q, before));
    const std::string emptyConfigArg = "--config=" + file.string();
    const char* emptyConfig[] = {"test", emptyConfigArg.c_str()};
    CHECK(q.parseFromArgv(2, emptyConfig) && equal(q, before));
    auto absent = q.loadFromFileDetailed(missing.string().c_str());
    CHECK(!absent.success && absent.diagnostic.error == RenderQualityParseError::IoError);
    CHECK(absent.diagnostic.source == missing.string() && !absent.diagnostic.message.empty());
    CHECK(equal(q, before) && !q.loadFromFile(missing.string().c_str()) && equal(q, before));
    // On Linux an opened directory fails while being read; this covers I/O
    // failures beyond a nonexistent path without depending on file ownership.
    auto unreadable = q.loadFromFileDetailed(dir.string().c_str());
    CHECK(!unreadable.success && unreadable.diagnostic.error == RenderQualityParseError::IoError);
    CHECK(unreadable.diagnostic.source == dir.string() && equal(q, before));

    // Every canonical name and alias is subject to the same admission rule.
    for (const auto& effect : kPostEffectCatalog) {
        const bool available = isPostEffectAvailable(effect);
        std::vector<std::string> names{std::string(effect.name)};
        for (auto alias : effect.aliases) if (!alias.empty()) names.emplace_back(alias);
        for (const auto& name : names) {
            q = RenderQuality::basic(); before = q;
            result = argvParse(q, {"test", "--" + name});
            CHECK(result.success == available);
            if (available) {
                CHECK(q.*effect.enabledFlag);
                q = RenderQuality::basic();
                writeFile(file, name + "=true\n");
                CHECK(q.loadFromFileDetailed(file.string().c_str()).success && q.*effect.enabledFlag);
            } else {
                CHECK(result.diagnostic.error == RenderQualityParseError::ProhibitedOption);
                CHECK(result.diagnostic.argvIndex == 1 && result.diagnostic.key == name);
                CHECK(equal(q, before));
                checkFileError(file, "bloom=true\n" + name + "=on\n", RenderQualityParseError::ProhibitedOption, 2, name, "on");
            }
            q.*effect.enabledFlag = true;
            result = argvParse(q, {"test", "--no-" + name});
            CHECK(result.success && !(q.*effect.enabledFlag));
            writeFile(file, name + "=false\n");
            q.*effect.enabledFlag = true;
            CHECK(q.loadFromFileDetailed(file.string().c_str()).success && !(q.*effect.enabledFlag));
        }
    }

    writeFile(file, "bloom=false\nshadow-map-size=1024\n");
    writeFile(second, "bloom=true\nshadow-map-size=2048\n");
    q = RenderQuality::basic();
    result = argvParse(q, {"test", "--no-bloom", "--config=" + file.string(), "--config=" + second.string(), "--shadow-map-size=4096"});
    CHECK(result.success && result.consumed && !q.bloomEnabled && q.shadowMapSize == 4096);
    result = argvParse(q, {"test", "--bloom", "--no-bloom", "--bloom"});
    CHECK(result.success && result.consumed && q.bloomEnabled);
    before = q;
    result = argvParse(q, {"test", "--unknown-app-flag=whatever", "--", "--no-bloom", "--config=" + missing.string()});
    CHECK(result.success && !result.consumed && equal(q, before));
    const char* nullArgument[] = {"test", "--no-bloom", nullptr};
    result = q.parseFromArgvDetailed(3, nullArgument);
    CHECK(!result.success && result.diagnostic.error == RenderQualityParseError::InvalidSyntax);
    CHECK(result.diagnostic.argvIndex == 2 && equal(q, before));
    const char* nullAfterBarrier[] = {"test", "--", nullptr};
    result = q.parseFromArgvDetailed(3, nullAfterBarrier);
    CHECK(result.success && !result.consumed && equal(q, before));
    const char* unknown[] = {"test", "--unknown-app-flag"};
    CHECK(!q.parseFromArgv(2, unknown) && equal(q, before));
    for (const std::string arg : {"--config", "--config="}) {
        result = argvParse(q, {"test", "--no-bloom", arg});
        CHECK(!result.success && result.diagnostic.error == RenderQualityParseError::InvalidValue);
        CHECK(result.diagnostic.source == "argv" && result.diagnostic.argvIndex == 2);
        CHECK(result.diagnostic.key == "config" && result.diagnostic.value.empty() && equal(q, before));
    }
    result = argvParse(q, {"test", "--no-bloom", "--shadows="});
    CHECK(!result.success && result.diagnostic.error == RenderQualityParseError::InvalidValue);
    CHECK(result.diagnostic.source == "argv" && result.diagnostic.argvIndex == 2 && equal(q, before));
    result = argvParse(q, {"test", "--no-bloom", "--shadow-map-size=4junk", "--motion-blur"});
    CHECK(!result.success && result.diagnostic.error == RenderQualityParseError::InvalidValue);
    CHECK(result.diagnostic.argvIndex == 2 && result.diagnostic.key == "shadow-map-size" && result.diagnostic.value == "4junk");
    CHECK(!result.diagnostic.message.empty() && equal(q, before));
    const char* bad[] = {"test", "--no-bloom", "--shadow-map-size=4junk"};
    CHECK(!q.parseFromArgv(3, bad) && equal(q, before));
    result = argvParse(q, {"test", "--no-bloom", "--config=" + file.string(), "--config=" + missing.string()});
    CHECK(!result.success && result.diagnostic.error == RenderQualityParseError::IoError && equal(q, before));
    CHECK(result.diagnostic.source == missing.string() && result.diagnostic.argvIndex == 3);
    writeFile(second, "shadows=false\nnot-a-setting=1\n");
    result = argvParse(q, {"test", "--bloom", "--config=" + file.string(), "--config=" + second.string()});
    CHECK(!result.success && result.diagnostic.error == RenderQualityParseError::UnknownKey);
    CHECK(result.diagnostic.source == second.string() && result.diagnostic.lineNumber == 2);
    CHECK(result.diagnostic.argvIndex == 3 && equal(q, before));

    // Parsing does not impose constructor-time policy for incompatible combinations.
    q = RenderQuality::basic();
    result = argvParse(q, {"test", "--render-mode=opaque-msaa", "--composite-msaa=1"});
    CHECK(result.success && q.compositeRenderMode == CompositeRenderMode::OpaqueMsaa && q.compositeSamples == 1);

    if (MGFX_ENABLE_DUOTONE_POST && MGFX_ENABLE_BLEACH_BYPASS_POST) {
        // Configs may contain both flags before CLI overrides are applied.
        // Only the final quality is subject to the construction policy.
        writeFile(file, "duotone=true\nbleach-bypass=true\n");
        q = RenderQuality::basic();
        result = argvParse(q, {"test", "--config=" + file.string(), "--no-duotone"});
        CHECK(result.success && !q.duotoneEnabled && q.bleachBypassEnabled);
        q.validateProductionPolicy();
        q = RenderQuality::basic();
        result = argvParse(q, {"test", "--no-bleach-bypass", "--config=" + file.string()});
        CHECK(result.success && q.duotoneEnabled && !q.bleachBypassEnabled);
        q.validateProductionPolicy();
        q = RenderQuality::basic();
        CHECK(q.loadFromFileDetailed(file.string().c_str()).success &&
              q.duotoneEnabled && q.bleachBypassEnabled);
        bool rejected = false;
        try { q.validateProductionPolicy(); }
        catch (const std::invalid_argument&) { rejected = true; }
        CHECK(rejected);
    }
}
