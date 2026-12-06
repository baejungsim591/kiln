// SPDX-License-Identifier: MIT
// kiln.assets: the portable half of reading a mod's files from its own folder (scan.h).
#include "scan.h"

#include <cwctype>

namespace ka {
namespace {

std::string utf8(const std::filesystem::path& p) {
    const auto u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}

}  // namespace

std::optional<FileId> choose_file_id(const std::optional<FileId>& id, int error,
                                    const std::function<std::optional<FileId>()>& legacy) {
    if (id && (id->high | id->low) != 0) return id;
    // ERROR_INVALID_FUNCTION, NOT_SUPPORTED, INVALID_PARAMETER, CALL_NOT_IMPLEMENTED, INVALID_LEVEL.
    if (!id && error != 1 && error != 50 && error != 87 && error != 120 && error != 124) return std::nullopt;
    return legacy();
}

bool scan_tree(const std::filesystem::path& root, const ListFn& list, const IdFn& id, size_t budget, FileIds* ids, std::string* why) {
    namespace fs = std::filesystem;
    std::vector<fs::path> stack{root};
    size_t seen = 0;
    while (!stack.empty()) {
        const fs::path dir = stack.back();
        stack.pop_back();
        const auto entries = list(dir);
        if (!entries) {
            *why = "cannot list " + utf8(dir);
            return false;
        }
        for (const auto& e : *entries) {
            if (e.name == L"." || e.name == L"..") continue;
            if (++seen > budget) {
                *why = "more than " + std::to_string(budget) + " entries below " + utf8(root);
                return false;
            }
            const fs::path p = dir / e.name;
            if (e.kind == Entry::Dir) {
                stack.push_back(p);
            } else if (e.kind == Entry::File) {
                const auto i = id(p);
                if (!i) {
                    *why = "cannot read the identity of " + utf8(p);
                    return false;
                }
                ids->insert(*i);
            }  // a link is not followed: what it names is no file of this folder
        }
    }
    return true;
}

CookedIds scan_load_order(const std::vector<std::filesystem::path>& mod_dirs, const ListFn& list, const IdFn& id, const AttrFn& attr,
                          size_t budget) {
    CookedIds out;
    for (const auto& mod : mod_dirs) {
        const auto root = mod / "assets" / "cooked";
        if (attr(root) != NameKind::Plain) continue;
        std::string why;
        if (!scan_tree(root, list, id, budget, &out.ids, &why)) {
            out.complete = false;
            out.cut.push_back(utf8(mod) + ": " + why);
        }
    }
    return out;
}

AliasVerdict alias_verdict(bool named_cooked, bool in_cooked_ids, bool ids_complete, CookedPolicy policy) {
    if (named_cooked) return AliasVerdict::Ok;
    if (in_cooked_ids) return AliasVerdict::Alias;
    if (ids_complete || policy == CookedPolicy::Any) return AliasVerdict::Ok;
    return policy == CookedPolicy::Local ? AliasVerdict::Unproven : AliasVerdict::UnprovenWarn;
}

bool names_plain(const std::filesystem::path& base, const std::filesystem::path& rel, const AttrFn& attr, std::string* why,
                 bool follow_links) {
    namespace fs = std::filesystem;
    if (!follow_links && (attr(base.parent_path()) != NameKind::Plain || attr(base.parent_path().parent_path()) != NameKind::Plain)) {
        *why = "the package cache root is missing or linked";
        return false;
    }
    switch (attr(base)) {
        case NameKind::Missing: *why = "cannot read " + utf8(base); return false;
        case NameKind::Link:
            if (follow_links) break;
            *why = "the mod's assets folder is a link or a junction: a mod's assets are read from its own folder only";
            return false;
        case NameKind::Plain: break;
    }
    fs::path cur = base;
    for (const auto& part : rel) {
        cur /= part;
        switch (attr(cur)) {
            case NameKind::Missing: *why = "cannot read " + utf8(base / rel) + " (no " + utf8(cur.lexically_relative(base)) + ")"; return false;
            case NameKind::Link:
                if (follow_links) break;
                *why = utf8(cur.lexically_relative(base)) + " is a link or a junction: a mod's assets are read from its own assets folder only";
                return false;
            case NameKind::Plain: break;
        }
    }
    return true;
}

bool final_inside(const std::wstring& root, const std::wstring& file) {
    if (root.empty() || file.size() <= root.size()) return false;
    const auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c; };
    for (size_t i = 0; i < root.size(); ++i)
        if (lower(root[i]) != lower(file[i])) return false;
    return root.back() == L'\\' || file[root.size()] == L'\\';
}

bool package_root(const std::filesystem::path& base, const FinalFn& final_of, bool follow_links, std::wstring* root, std::string* why) {
    root->clear();
    if (follow_links) return true;
    const std::wstring assets = final_of(base), mod = final_of(base.parent_path());
    if (assets.empty() || mod.empty()) {
        *why = "cannot open " + utf8(base);
        return false;
    }
    if (!final_inside(mod, assets)) {
        *why = "the mod's assets folder is a link or a junction: a mod's assets are read from its own folder only";
        return false;
    }
    *root = assets;
    return true;
}

bool named_in_cooked(const std::filesystem::path& rel) {
    auto it = rel.begin();
    if (it == rel.end()) return false;
    std::wstring first = it->wstring();
    for (auto& c : first) c = static_cast<wchar_t>(std::towlower(c));
    return first == L"cooked" && ++it != rel.end();
}

}  // namespace ka
