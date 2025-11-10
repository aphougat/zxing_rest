#include <iostream>
#include <vector>
#include <string>
#include <string_view>
#include <cstdlib>
#include <algorithm>
#include <map>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "httplib.h"
#include "json.hpp"

#include "ReadBarcode.h"
#include "ReaderOptions.h"
#include "Result.h"
#include "ImageView.h"
#include "BarcodeFormat.h"

using json = nlohmann::json;


static inline std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char) std::tolower(c); });
    return s;
}

static inline std::string trim(std::string s) {
    auto not_space = [](int ch) { return !std::isspace(ch); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

// naive kv parser for Content-Disposition; looks for name="..." and filename="..."
static inline std::string kv_from_cd(const std::string &cd, const char *key) {
    auto low = to_lower(cd);
    auto k = std::string(key);
    auto pos = low.find(k);
    if (pos == std::string::npos) return {};
    pos += k.size();
    if (pos >= cd.size()) return {};
    if (cd[pos] == '=') ++pos;
    while (pos < cd.size() && (cd[pos] == ' ')) ++pos;
    if (pos < cd.size() && cd[pos] == '"') {
        auto end = cd.find('"', pos + 1);
        if (end != std::string::npos) return cd.substr(pos + 1, end - (pos + 1));
    } else {
        // token until ; or end
        auto end = cd.find(';', pos);
        auto val = cd.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        return trim(val);
    }
    return {};
}

struct MultipartOut {
    std::vector<unsigned char> file;
    std::string file_field_name;
    std::map<std::string, std::string> fields; // other text fields
};

// Extract first file and all text fields from multipart body
static bool parse_multipart(const std::string &content_type, const std::string &body, MultipartOut &out) {
    auto ct_low = to_lower(content_type);
    if (ct_low.find("multipart/form-data") == std::string::npos) return false;

    auto bp = ct_low.find("boundary=");
    if (bp == std::string::npos) return false;
    std::string boundary = content_type.substr(bp + 9);
    boundary = trim(boundary);
    if (!boundary.empty() && boundary.front() == '"' && boundary.back() == '"' && boundary.size() >= 2)
        boundary = boundary.substr(1, boundary.size() - 2);

    const std::string dash_boundary = "--" + boundary;
    const std::string end_boundary = "--" + boundary + "--";
    const std::string CRLF = "\r\n";

    size_t pos = body.find(dash_boundary);
    if (pos == std::string::npos) return false;

    while (pos != std::string::npos) {
        size_t part_start = pos + dash_boundary.size();
        if (part_start + 2 > body.size()) break;
        if (body.compare(part_start, 2, "--") == 0) break; // end
        if (body.compare(part_start, 2, "\r\n") == 0) part_start += 2;

        size_t header_end = body.find("\r\n\r\n", part_start);
        if (header_end == std::string::npos) break;
        std::string headers_block = body.substr(part_start, header_end - part_start);

        // parse headers we care about
        std::string name, filename;
        {
            size_t ls = 0;
            while (ls <= headers_block.size()) {
                size_t le = headers_block.find("\r\n", ls);
                auto line = headers_block.substr(ls, (le == std::string::npos ? headers_block.size() - ls : le - ls));
                auto low = to_lower(line);
                if (low.rfind("content-disposition:", 0) == 0) {
                    // e.g. form-data; name="file"; filename="x.png"
                    name = kv_from_cd(line, "name");
                    filename = kv_from_cd(line, "filename");
                }
                if (le == std::string::npos) break;
                ls = le + 2;
            }
        }

        size_t data_start = header_end + 4;
        // find next delimiter
        size_t next = body.find(CRLF + dash_boundary, data_start);
        if (next == std::string::npos) next = body.find(dash_boundary, data_start);
        if (next == std::string::npos) break;

        // strip trailing CRLF from data if present
        size_t data_end = next;
        if (data_end >= 2 && body.compare(data_end - 2, 2, "\r\n") == 0) data_end -= 2;

        if (!filename.empty()) {
            // file part
            const char *p = body.data() + data_start;
            out.file.assign(p, p + (data_end - data_start));
            out.file_field_name = name.empty() ? "file" : name;
            // we intentionally keep looping to collect text fields too,
            // but if you want first file only, you could 'return true;' here
        } else if (!name.empty()) {
            // text field
            auto val = body.substr(data_start, data_end - data_start);
            out.fields[name] = val;
        }

        // next part
        pos = body.find(dash_boundary, next + dash_boundary.size());
    }

    return !out.file.empty();
}

// -------- ZXing helpers

static std::vector<uint8_t> to_grayscale(const unsigned char *pixels, int w, int h, int comp) {
    std::vector<uint8_t> gray((size_t) w * h);
    const unsigned char *p = pixels;
    for (int i = 0; i < w * h; ++i) {
        unsigned char r = p[0], g = p[1], b = p[2];
        gray[i] = (uint8_t) (0.299 * r + 0.587 * g + 0.114 * b);
        p += comp;
    }
    return gray;
}

static json result_to_json(const ZXing::Result &r) {
    json j;
    j["text"] = r.text();
    j["format"] = ZXing::ToString(r.format());
    j["isValid"] = r.isValid();
    j["symbology"] = r.symbologyIdentifier();
    return j;
}

static json decode_image_bytes(const unsigned char* data, size_t size, const ZXing::ReaderOptions& opts) {
    int w = 0, h = 0, comp = 0;
    // req_comp = 1  => always returns 1-channel (grayscale)
    unsigned char* img = stbi_load_from_memory(data, (int)size, &w, &h, &comp, 1);
    if (!img) return json{{"error","Unable to read image. Unsupported/invalid file?"}};

    std::vector<uint8_t> gray(img, img + (size_t)w * h);
    stbi_image_free(img);

    ZXing::ImageView iv(gray.data(), w, h, ZXing::ImageFormat::Lum);

    ZXing::ReaderOptions ro = opts;
    ro.setTryHarder(true);
    ro.setTryRotate(true);
    auto results = ZXing::ReadBarcodes(iv, ro);

    json out; out["count"] = results.size();
    json arr = json::array();
    for (const auto& r : results) arr.push_back(result_to_json(r));
    out["results"] = arr;
    return out;
}


static ZXing::BarcodeFormats parse_formats_csv(const std::string &csv) {
    ZXing::BarcodeFormats fmts;
    size_t s = 0;
    while (s <= csv.size()) {
        size_t p = csv.find(',', s);
        std::string t = csv.substr(s, p == std::string::npos ? std::string::npos : p - s);
        if (!t.empty()) fmts |= ZXing::BarcodeFormatFromString(t);
        if (p == std::string::npos) break;
        s = p + 1;
    }
    return fmts;
}

static std::string join_params(const httplib::Params &params) {
    std::string s;
    bool first = true;
    for (const auto &kv: params) {
        if (!first) s += '&';
        first = false;
        s += kv.first;
        s += '=';
        s += kv.second;
    }
    return s;
}

// -------- main

int main() {
    const char *bind_host = std::getenv("BIND_HOST");
    const char *bind_port = std::getenv("PORT");
    std::string host = bind_host ? bind_host : "0.0.0.0";
    int port = bind_port ? std::stoi(bind_port) : 8080;

    httplib::Server svr;

    // Accept clients that send 'Expect: 100-continue'
    svr.set_expect_100_continue_handler([](const httplib::Request &req, httplib::Response &) { return true; });

    // Cap upload size (bump if testing big files)
    svr.set_payload_max_length(50 * 1024 * 1024);

    // Optional logger
    svr.set_logger([](const httplib::Request &req, const httplib::Response &res) {
        std::cerr << req.method << " " << req.path
                << " qs=" << join_params(req.params)
                << " body=" << req.body.size() << "B -> " << res.status << "\n";
    });

    // Health
    svr.Get("/healthz", [](const httplib::Request &, httplib::Response &res) {
        res.set_content(R"({"status":"ok"})", "application/json");
    });

    // Debug echo (see what server receives)
    svr.Post("/debug/echo", [](const httplib::Request &req, httplib::Response &res) {
        json j;
        j["method"] = req.method;
        j["path"] = req.path;
        j["query"] = join_params(req.params);
        json hdr = json::object();
        for (auto &h: req.headers) hdr[h.first] = h.second;
        j["headers"] = hdr;
        j["body_bytes"] = req.body.size();
        res.set_content(j.dump(2), "application/json");
    });

    // Decode
    svr.Post("/decode", [](const httplib::Request &req, httplib::Response &res) {
        try {
            std::vector<unsigned char> bytes;
            std::map<std::string, std::string> form_fields;

            // Detect multipart by header
            std::string ctype;
            if (auto it = req.headers.find("Content-Type"); it != req.headers.end()) ctype = it->second;

            bool got_file = false;
            if (!ctype.empty() && to_lower(ctype).find("multipart/form-data") != std::string::npos) {
                MultipartOut mp;
                got_file = parse_multipart(ctype, req.body, mp);
                if (got_file) bytes.swap(mp.file);
                form_fields = std::move(mp.fields);
            }

            // Fallback to raw
            if (!got_file && !req.body.empty()) {
                bytes.assign(req.body.begin(), req.body.end());
                got_file = true;
            }

            if (!got_file || bytes.empty()) {
                res.status = 400;
                res.set_content(R"({"error":"No image provided. Use multipart 'file' or raw body."})",
                                "application/json");
                return;
            }

            // Reader options (merge query params + multipart text fields)
            ZXing::ReaderOptions opts;

            auto has = [&](const std::string &k, std::string &val) {
                // query string first
                if (auto it = req.params.find(k); it != req.params.end()) {
                    val = it->second;
                    return true;
                }
                // then multipart text fields
                if (auto it = form_fields.find(k); it != form_fields.end()) {
                    val = it->second;
                    return true;
                }
                return false;
            };

            std::string v;
            if (has("try_harder", v) && v == "1") opts.setTryHarder(true);
            if (has("also_inverted", v) && v == "1") opts.setTryInvert(true);
            if (has("formats", v)) {
                auto fmts = parse_formats_csv(v);
                if (!fmts.empty()) opts.setFormats(fmts);
            }

            if (auto it = req.params.find("formats"); it != req.params.end()) {
                auto fmts = parse_formats_csv(it->second);
                if (!fmts.empty()) opts.setFormats(fmts);
            } else {
                using BF = ZXing::BarcodeFormat;
                opts.setFormats(BF::Code128 | BF::EAN13 | BF::UPCA | BF::EAN8 | BF::Code39);
            }

            auto out = decode_image_bytes(bytes.data(), bytes.size(), opts);
            res.set_content(out.dump(), "application/json");
        } catch (const std::exception &ex) {
            res.status = 500;
            res.set_content(json{{"error", ex.what()}}.dump(), "application/json");
        }
    });

    std::cout << "Listening on " << host << ":" << port << " ...\n";
    svr.listen(host.c_str(), port);
    return 0;
}
