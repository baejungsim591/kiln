// SPDX-License-Identifier: MIT
// missing_item_texts.h: the texts of Kiln's "Missing mod item". The compiled-in English against runtime/locales/en.json (argv[1]
// is the locales folder), every locale file's four texts and their placeholders against English's, the locale reader (nested and
// dotted keys, a partial translation, comments, a file it cannot read, the primary-subtag keys) and the formatting of a copy's
// description ({item}, {mod}, {id}). argv[2] is a scratch folder.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

#include "../missing_item_texts.h"

namespace fs = std::filesystem;
namespace mi = kc::missing;

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                     \
    do {                                                             \
        ++g_checks;                                                  \
        if (!(c)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                \
        }                                                            \
    } while (0)

static std::set<std::string> placeholders(const std::string& s) {
    std::set<std::string> out;
    for (size_t i = 0; (i = s.find('{', i)) != std::string::npos;) {
        const size_t e = s.find('}', i);
        if (e == std::string::npos) break;
        out.insert(s.substr(i, e - i + 1));
        i = e + 1;
    }
    return out;
}

static void write(const fs::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary) << text;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: missing_item_texts_test <runtime/locales> <scratch folder>\n");
        return 2;
    }
    const fs::path locales = argv[1], scratch = argv[2];
    fs::create_directories(scratch);
    const mi::Texts& en = mi::english();

    // ---- the compiled-in English is en.json's, key by key ----
    {
        std::ifstream in(locales / "en.json", std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false, true);
        CHECK(doc.is_object());
        mi::Texts file;
        CHECK(mi::read_texts(doc, &file));
        CHECK(file.name == en.name && file.description == en.description && file.from == en.from && file.from_unknown == en.from_unknown);
        CHECK(en.name == "Missing mod item");
        CHECK(placeholders(en.name).empty() && placeholders(en.description).empty());
        CHECK((placeholders(en.from) == std::set<std::string>{"{item}", "{mod}", "{id}"}));
        CHECK((placeholders(en.from_unknown) == std::set<std::string>{"{id}"}));
    }

    // ---- every locale file: the four texts, and exactly English's placeholders in each ----
    int files = 0;
    for (const auto& e : fs::directory_iterator(locales)) {
        if (e.path().extension() != ".json") continue;
        ++files;
        const std::string name = e.path().filename().string();
        std::ifstream in(e.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false, true);
        CHECK(doc.is_object());
        for (const char* key : {mi::kKeyName, mi::kKeyDescription, mi::kKeyFrom, mi::kKeyFromUnknown}) {
            const nlohmann::json* v = mi::find_key(doc, key);
            const bool ok = v && v->is_string() && !v->get<std::string>().empty();
            if (!ok) std::printf("  %s lacks %s\n", name.c_str(), key);
            CHECK(ok);
            if (!ok) continue;
            const nlohmann::json* english = nullptr;
            const nlohmann::json enDoc = [&] {
                std::ifstream f(locales / "en.json", std::ios::binary);
                return nlohmann::json::parse(std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()), nullptr, false, true);
            }();
            english = mi::find_key(enDoc, key);
            CHECK(english != nullptr);
            if (english && placeholders(v->get<std::string>()) != placeholders(english->get<std::string>())) {
                std::printf("  %s: %s has other placeholders than English\n", name.c_str(), key);
                CHECK(false);
            }
        }
    }
    CHECK(files == 11);

    // ---- the reader over the real folder: all 11 languages, plus the primary subtags ----
    {
        std::vector<std::string> skipped;
        const auto all = mi::load_locales(locales, &skipped);
        CHECK(skipped.empty());
        for (const char* k : {"*", "en", "de", "fr", "es", "pt-br", "pt", "it", "pl", "ru", "ja", "ko", "zh-cn", "zh"})
            CHECK(all.count(k) == 1);
        CHECK(all.at("de").name == "Fehlender Mod-Gegenstand");
        CHECK(all.at("pt").name == all.at("pt-br").name);  // a pt-pt game finds the nearest language
        CHECK(all.at("zh").name == all.at("zh-cn").name);
        CHECK(all.at("ko").from_unknown.find("{id}") != std::string::npos);
        CHECK(all.at("*").name == en.name && all.at("en").description == en.description);
    }

    // ---- the reader's rules, over made-up folders ----
    {
        const fs::path d = scratch / "locales";
        fs::remove_all(d);
        fs::create_directories(d);
        write(d / "xx.json", R"({ "content": { "missing_item": { "name": "XX name", "description": "XX description" } } })");  // partial
        write(d / "yy-ZZ.json", "// a comment, as a mod's locale file may have\n{\"content.missing_item.name\": \"YY name\", "
                                "\"content.missing_item.from_unknown\": \"YY {id}\"}");  // dotted keys, comment
        write(d / "zh-tw.json", R"({ "content": { "missing_item.name": "TW name" } })");                                   // a mixed form
        write(d / "zh-cn.json", R"({ "content": { "missing_item": { "name": "CN name" } } })");
        write(d / "pt.json", R"({ "content": { "missing_item": { "name": "PT own" } } })");
        write(d / "pt-BR.json", R"({ "content": { "missing_item": { "name": "BR name" } } })");
        write(d / "broken.json", "{ not json");
        write(d / "other.json", R"({ "menu": { "mods": "nothing of ours" } })");  // no key of ours: skipped quietly
        write(d / "en.json", R"({ "content": { "missing_item": { "name": "changed in the file" } } })");  // English is compiled in
        write(d / "readme.txt", "not a locale");
        std::vector<std::string> skipped;
        const auto all = mi::load_locales(d, &skipped);
        CHECK(skipped.size() == 1 && skipped[0].find("broken.json") == 0);
        CHECK(all.at("xx").name == "XX name" && all.at("xx").description == "XX description");
        CHECK(all.at("xx").from == en.from && all.at("xx").from_unknown == en.from_unknown);  // the rest is English's
        CHECK(all.at("yy-zz").name == "YY name" && all.at("yy-zz").from_unknown == "YY {id}");  // the file stem, lower case
        CHECK(all.at("yy").name == "YY name");                                                 // its primary subtag
        CHECK(all.at("zh-tw").name == "TW name");
        CHECK(all.at("zh-cn").name == "CN name");
        CHECK(all.at("zh").name == "CN name");  // zh-cn sorts before zh-tw: the first file gives the primary
        CHECK(all.at("pt").name == "PT own");   // a file of that very key wins over a derived one
        CHECK(all.at("pt-br").name == "BR name");
        CHECK(all.count("broken") == 0 && all.count("other") == 0 && all.count("readme") == 0);
        CHECK(all.at("en").name == en.name && all.at("*").name == en.name);  // not the file's
        // a folder that is not there: English only, no throw
        const auto none = mi::load_locales(scratch / "no-such-folder");
        CHECK(none.size() == 2 && none.count("en") && none.count("*"));
    }

    // ---- formatting ----
    {
        CHECK(mi::format("{item} from the mod {mod} (id {id}).", "Frost Wand", "Kiln Shaper", 0xd115f667u) ==
              "Frost Wand from the mod Kiln Shaper (id 0xd115f667).");
        CHECK(mi::format("(id {id})", "", "", 0x1u) == "(id 0x00000001)");
        CHECK(mi::format("no placeholders", "a", "b", 1) == "no placeholders");
        CHECK(mi::format("{id} {id}", "a", "b", 0xabu) == "0x000000ab 0x000000ab");
        // a value is never read as a placeholder
        CHECK(mi::format("{item} / {mod}", "{mod}", "{id}", 7) == "{mod} / {id}");
        // cut to 64 bytes at a UTF-8 boundary; control characters go
        CHECK(mi::clean(std::string(100, 'a')) == std::string(64, 'a'));
        const std::string jp = std::string(63, 'a') + "\xE3\x81\x82";  // 63 bytes + a 3-byte character: 66
        CHECK(mi::clean(jp) == std::string(63, 'a'));                 // the character does not fit: not cut in the middle
        const std::string jp2 = std::string(61, 'a') + "\xE3\x81\x82";  // exactly 64
        CHECK(mi::clean(jp2) == jp2);
        CHECK(mi::clean("a\nb\tc\x01" "d") == "abcd");
        CHECK(mi::format("{item}", std::string(80, 'x'), "", 1) == std::string(64, 'x'));
    }

    std::printf("missing-item-texts-test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
