#pragma once

#include <string>
#include <vector>

namespace quantra {

// Origin allowlist shared by all platforms.
// Matching is exact or prefix+boundary: "https://app.localhost" allows
// "https://app.localhost" and "https://app.localhost/path" but NOT
// "https://app.localhost.evil.com" ('.' is not a boundary char).
class OriginPolicy {
public:
    void add(const std::string& origin) {
        std::string o = normalize(origin);
        if (!o.empty()) origins_.push_back(std::move(o));
    }

    // Accepts either a bare origin ("https://app.localhost") or a full URL
    // ("https://app.localhost/path?q=1") — the boundary char after the
    // configured origin must be '/', ':', '?', '#' or end-of-string.
    bool is_allowed(const std::string& url_or_source) const {
        std::string src = normalize(url_or_source);
        if (src.empty()) return false;
        for (const auto& origin : origins_) {
            if (src == origin) return true;
            if (src.size() > origin.size() && src.compare(0, origin.size(), origin) == 0) {
                char next = src[origin.size()];
                if (next == '/' || next == ':' || next == '?' || next == '#') {
                    return true;
                }
            }
        }
        return false;
    }

    bool empty() const { return origins_.empty(); }

    // "scheme://host[:port]" prefix of a URL, or "" if unparseable.
    static std::string origin_of(const std::string& url) {
        auto scheme_end = url.find("://");
        if (scheme_end == std::string::npos) return "";
        auto host_start = scheme_end + 3;
        auto path_start = url.find('/', host_start);
        return url.substr(0, path_start == std::string::npos ? url.size() : path_start);
    }

private:
    static std::string normalize(std::string s) {
        while (!s.empty() && s.back() == '/') s.pop_back();
        return s;
    }
    std::vector<std::string> origins_;
};

} // namespace quantra
