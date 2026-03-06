/*
 * MarketOS — Supermarket Inventory & Checkout System
 * C++ Backend with Embedded HTTP Server + Web Frontend
 *
 * Build:  g++ -std=c++17 -O2 -o marketos main.cpp -lpthread
 * Run:    ./marketos
 * Open:   http://localhost:8080
 */

#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <pthread.h>

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <mutex>
#include <thread>
#include <atomic>
#include <functional>
#include <algorithm>
#include <chrono>
#include <random>
#include <iomanip>
#include <cstring>
#include <cassert>
#include <regex>
#include <stdexcept>
#include <ctime>

// ═══════════════════════════════════════════════════════════════
//  Minimal JSON serialiser / parser
//  Supports: null, bool, number (double), string, array, object
// ═══════════════════════════════════════════════════════════════
struct Json {
    enum Type { NUL, BOOL, NUMBER, STRING, ARRAY, OBJECT };
    Type type = NUL;
    bool   b   = false;
    double n   = 0;
    std::string s;
    std::vector<Json>                        arr;
    std::vector<std::pair<std::string,Json>> obj;  // ordered

    // constructors
    Json()                  : type(NUL)    {}
    Json(bool v)            : type(BOOL),   b(v)  {}
    Json(double v)          : type(NUMBER), n(v)  {}
    Json(int v)             : type(NUMBER), n(v)  {}
    Json(long long v)       : type(NUMBER), n((double)v) {}
    Json(const std::string& v) : type(STRING), s(v) {}
    Json(const char* v)     : type(STRING), s(v)  {}

    static Json array()  { Json j; j.type = ARRAY;  return j; }
    static Json object() { Json j; j.type = OBJECT; return j; }

    // object access
    Json& operator[](const std::string& key) {
        for (auto& p : obj) if (p.first == key) return p.second;
        obj.push_back({key, Json()});
        return obj.back().second;
    }
    const Json& operator[](const std::string& key) const {
        static Json null_val;
        for (auto& p : obj) if (p.first == key) return p.second;
        return null_val;
    }
    bool has(const std::string& key) const {
        for (auto& p : obj) if (p.first == key) return true;
        return false;
    }
    void set(const std::string& key, Json v) { (*this)[key] = v; }

    // array
    void push(Json v) { arr.push_back(v); }
    size_t size() const { return type==ARRAY ? arr.size() : obj.size(); }

    // primitive getters
    bool        asBool()   const { return b; }
    double      asDouble() const { return n; }
    long long   asLong()   const { return (long long)n; }
    std::string asString() const { return s; }

    // serialise
    std::string dump(int indent=0, int cur=0) const {
        std::string pad(cur,' '), ipad(cur+indent,' ');
        std::ostringstream o;
        switch(type) {
            case NUL:    o << "null"; break;
            case BOOL:   o << (b?"true":"false"); break;
            case NUMBER: {
                if (n == (long long)n) o << (long long)n;
                else o << std::fixed << std::setprecision(4) << n;
                break;
            }
            case STRING: {
                o << '"';
                for (char c : s) {
                    if      (c=='"')  o << "\\\"";
                    else if (c=='\\') o << "\\\\";
                    else if (c=='\n') o << "\\n";
                    else if (c=='\r') o << "\\r";
                    else if (c=='\t') o << "\\t";
                    else              o << c;
                }
                o << '"';
                break;
            }
            case ARRAY: {
                o << '[';
                if (indent) o << '\n';
                for (size_t i=0;i<arr.size();i++) {
                    if (indent) o << ipad;
                    o << arr[i].dump(indent, cur+indent);
                    if (i+1<arr.size()) o << ',';
                    if (indent) o << '\n';
                }
                if (indent) o << pad;
                o << ']';
                break;
            }
            case OBJECT: {
                o << '{';
                if (indent) o << '\n';
                for (size_t i=0;i<obj.size();i++) {
                    if (indent) o << ipad;
                    o << '"' << obj[i].first << '"' << ':';
                    if (indent) o << ' ';
                    o << obj[i].second.dump(indent, cur+indent);
                    if (i+1<obj.size()) o << ',';
                    if (indent) o << '\n';
                }
                if (indent) o << pad;
                o << '}';
                break;
            }
        }
        return o.str();
    }
};

// JSON parser
struct JsonParser {
    const std::string& src;
    size_t pos = 0;

    JsonParser(const std::string& s) : src(s) {}

    void skipWS() { while (pos<src.size() && isspace(src[pos])) pos++; }

    Json parse() {
        skipWS();
        if (pos >= src.size()) return Json();
        char c = src[pos];
        if (c=='{')  return parseObject();
        if (c=='[')  return parseArray();
        if (c=='"')  return parseString();
        if (c=='t')  { pos+=4; return Json(true); }
        if (c=='f')  { pos+=5; return Json(false); }
        if (c=='n')  { pos+=4; return Json(); }
        return parseNumber();
    }

    Json parseObject() {
        Json j = Json::object();
        pos++; // {
        skipWS();
        if (src[pos]=='}') { pos++; return j; }
        while (pos<src.size()) {
            skipWS();
            auto key = parseString().asString();
            skipWS(); pos++; // :
            skipWS();
            j.set(key, parse());
            skipWS();
            if (pos<src.size() && src[pos]==',') pos++;
            skipWS();
            if (pos<src.size() && src[pos]=='}') { pos++; break; }
        }
        return j;
    }

    Json parseArray() {
        Json j = Json::array();
        pos++; // [
        skipWS();
        if (pos<src.size() && src[pos]==']') { pos++; return j; }
        while (pos<src.size()) {
            skipWS();
            j.push(parse());
            skipWS();
            if (pos<src.size() && src[pos]==',') pos++;
            skipWS();
            if (pos<src.size() && src[pos]==']') { pos++; break; }
        }
        return j;
    }

    Json parseString() {
        pos++; // "
        std::string out;
        while (pos<src.size() && src[pos]!='"') {
            if (src[pos]=='\\') {
                pos++;
                if (pos>=src.size()) break;
                char e=src[pos];
                if      (e=='"')  out+='"';
                else if (e=='\\') out+='\\';
                else if (e=='n')  out+='\n';
                else if (e=='r')  out+='\r';
                else if (e=='t')  out+='\t';
                else              out+=e;
            } else { out+=src[pos]; }
            pos++;
        }
        pos++; // "
        return Json(out);
    }

    Json parseNumber() {
        size_t start=pos;
        if (pos<src.size() && src[pos]=='-') pos++;
        while (pos<src.size() && (isdigit(src[pos])||src[pos]=='.'||src[pos]=='e'||src[pos]=='E'||src[pos]=='+'||src[pos]=='-'))
            pos++;
        return Json(std::stod(src.substr(start, pos-start)));
    }
};

Json parseJson(const std::string& s) {
    JsonParser p(s);
    return p.parse();
}

// ═══════════════════════════════════════════════════════════════
//  Product & Database
// ═══════════════════════════════════════════════════════════════
struct Product {
    long long   barcode;
    std::string name;
    std::string category;
    double      price;
    int         quantity;
};

Json productToJson(const Product& p) {
    Json j = Json::object();
    j["barcode"]  = Json((long long)p.barcode);
    j["name"]     = Json(p.name);
    j["category"] = Json(p.category);
    j["price"]    = Json(p.price);
    j["quantity"] = Json((long long)p.quantity);
    return j;
}

Product productFromJson(const Json& j) {
    Product p;
    p.barcode  = j["barcode"].asLong();
    p.name     = j["name"].asString();
    p.category = j["category"].asString();
    p.price    = j["price"].asDouble();
    p.quantity = (int)j["quantity"].asLong();
    return p;
}

class Database {
public:
    std::string filepath;
    std::vector<Product> products;
    long long nextBarcode = 100000000000LL;
    std::mutex mtx;

    void load(const std::string& path) {
        filepath = path;
        std::ifstream f(path);
        if (!f.good()) { seed(); save(); return; }
        std::string content((std::istreambuf_iterator<char>(f)),
                             std::istreambuf_iterator<char>());
        if (content.empty()) { seed(); save(); return; }
        try {
            Json root = parseJson(content);
            nextBarcode = root["nextBarcode"].asLong();
            for (auto& jv : root["products"].arr)
                products.push_back(productFromJson(jv));
        } catch (...) { seed(); save(); }
    }

    void save() {
        Json root = Json::object();
        root["nextBarcode"] = Json(nextBarcode);
        Json arr = Json::array();
        for (auto& p : products) arr.push(productToJson(p));
        root["products"] = arr;
        std::ofstream f(filepath);
        f << root.dump(2);
    }

    long long genBarcode() { return nextBarcode++; }

    Product* findByBarcode(long long bc) {
        for (auto& p : products) if (p.barcode == bc) return &p;
        return nullptr;
    }

    bool addProduct(const std::string& name, const std::string& cat,
                    double price, int qty, long long& outBc) {
        Product p;
        p.barcode  = genBarcode();
        p.name     = name;
        p.category = cat;
        p.price    = price;
        p.quantity  = qty;
        outBc = p.barcode;
        products.push_back(p);
        save();
        return true;
    }

    bool removeProduct(long long bc) {
        auto it = std::remove_if(products.begin(), products.end(),
                                 [bc](const Product& p){ return p.barcode==bc; });
        if (it == products.end()) return false;
        products.erase(it, products.end());
        save(); return true;
    }

    bool updateProduct(long long bc, const std::string& name,
                       const std::string& cat, double price, int qty) {
        Product* p = findByBarcode(bc);
        if (!p) return false;
        p->name     = name;
        p->category = cat;
        p->price    = price;
        p->quantity  = qty;
        save(); return true;
    }

    bool reduceStock(long long bc, int qty) {
        Product* p = findByBarcode(bc);
        if (!p || p->quantity < qty) return false;
        p->quantity -= qty;
        save(); return true;
    }

    void seed() {
        struct S { const char* name; const char* cat; double price; int qty; };
        S items[] = {
            {"Whole Milk 1L",        "Dairy",      1.99,  50},
            {"Cheddar Cheese 200g",  "Dairy",      3.49,  30},
            {"White Bread",          "Bakery",     2.29,  40},
            {"Sourdough Loaf",       "Bakery",     3.99,  20},
            {"Chicken Breast 1kg",   "Meat",       7.99,  25},
            {"Ground Beef 500g",     "Meat",       5.49,  20},
            {"Apple Bag 1kg",        "Produce",    2.49,  60},
            {"Banana Bunch",         "Produce",    1.29,  45},
            {"Orange Juice 1L",      "Beverages",  3.19,  35},
            {"Sparkling Water 6pk",  "Beverages",  4.99,  28},
            {"Frozen Pizza",         "Frozen",     5.99,  18},
            {"Potato Chips 200g",    "Snacks",     2.79,  55},
        };
        for (auto& s : items) {
            long long bc;
            addProduct(s.name, s.cat, s.price, s.qty, bc);
        }
        nextBarcode = 100000000012LL;
    }
};

// ═══════════════════════════════════════════════════════════════
//  HTTP Server (POSIX sockets, no external libs)
// ═══════════════════════════════════════════════════════════════
struct HttpRequest {
    std::string method;
    std::string path;
    std::string query;
    std::unordered_map<std::string,std::string> headers;
    std::string body;
    std::unordered_map<std::string,std::string> params; // path params
};

struct HttpResponse {
    int status = 200;
    std::string statusText = "OK";
    std::unordered_map<std::string,std::string> headers;
    std::string body;

    void json(const std::string& j) {
        headers["Content-Type"] = "application/json";
        body = j;
    }
    void html(const std::string& h) {
        headers["Content-Type"] = "text/html; charset=utf-8";
        body = h;
    }
    void text(const std::string& t) {
        headers["Content-Type"] = "text/plain";
        body = t;
    }
    void error(int code, const std::string& msg) {
        status = code;
        statusText = msg;
        headers["Content-Type"] = "application/json";
        body = "{\"error\":\"" + msg + "\"}";
    }

    std::string build() const {
        std::ostringstream o;
        o << "HTTP/1.1 " << status << " " << statusText << "\r\n";
        o << "Access-Control-Allow-Origin: *\r\n";
        o << "Access-Control-Allow-Methods: GET,POST,PUT,DELETE,OPTIONS\r\n";
        o << "Access-Control-Allow-Headers: Content-Type\r\n";
        o << "Connection: close\r\n";
        for (auto& h : headers)
            o << h.first << ": " << h.second << "\r\n";
        o << "Content-Length: " << body.size() << "\r\n";
        o << "\r\n";
        o << body;
        return o.str();
    }
};

using Handler = std::function<void(const HttpRequest&, HttpResponse&)>;

struct Route {
    std::string method;
    std::string pattern; // e.g. /api/products/:id
    Handler handler;
};

// URL decode
static std::string urlDecode(const std::string& s) {
    std::string out;
    for (size_t i=0; i<s.size(); i++) {
        if (s[i]=='%' && i+2<s.size()) {
            int v = std::stoi(s.substr(i+1,2), nullptr, 16);
            out += (char)v; i+=2;
        } else if (s[i]=='+') out += ' ';
        else out += s[i];
    }
    return out;
}

// Parse query string → map
[[maybe_unused]] static std::unordered_map<std::string,std::string> parseQuery(const std::string& q) {
    std::unordered_map<std::string,std::string> m;
    std::istringstream ss(q);
    std::string token;
    while (std::getline(ss, token, '&')) {
        auto eq = token.find('=');
        if (eq != std::string::npos)
            m[urlDecode(token.substr(0,eq))] = urlDecode(token.substr(eq+1));
    }
    return m;
}

class HttpServer {
    int serverFd = -1;
    std::atomic<bool> running{false};
    std::vector<Route> routes;
    std::string staticHtml; // the entire SPA

    bool matchRoute(const Route& r, const std::string& method,
                    const std::string& path,
                    std::unordered_map<std::string,std::string>& params) {
        if (r.method != method && r.method != "*") return false;
        // tokenise both
        auto split = [](const std::string& s, char d) {
            std::vector<std::string> v;
            std::istringstream ss(s);
            std::string t;
            while (std::getline(ss,t,d)) if (!t.empty()) v.push_back(t);
            return v;
        };
        auto rp = split(r.pattern, '/');
        auto pp = split(path, '/');
        if (rp.size() != pp.size()) return false;
        params.clear();
        for (size_t i=0;i<rp.size();i++) {
            if (rp[i][0]==':') params[rp[i].substr(1)] = pp[i];
            else if (rp[i]!=pp[i]) return false;
        }
        return true;
    }

    HttpRequest parseRequest(const std::string& raw) {
        HttpRequest req;
        std::istringstream ss(raw);
        std::string line;
        // request line
        std::getline(ss, line);
        if (!line.empty() && line.back()=='\r') line.pop_back();
        std::istringstream rl(line);
        std::string fullPath;
        rl >> req.method >> fullPath;
        auto qpos = fullPath.find('?');
        if (qpos != std::string::npos) {
            req.path  = fullPath.substr(0, qpos);
            req.query = fullPath.substr(qpos+1);
        } else { req.path = fullPath; }
        // headers
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back()=='\r') line.pop_back();
            if (line.empty()) break;
            auto colon = line.find(':');
            if (colon != std::string::npos) {
                auto key = line.substr(0, colon);
                auto val = line.substr(colon+2);
                std::transform(key.begin(),key.end(),key.begin(),::tolower);
                req.headers[key] = val;
            }
        }
        // body
        int len = 0;
        if (req.headers.count("content-length"))
            len = std::stoi(req.headers["content-length"]);
        if (len > 0) {
            req.body.resize(len);
            ss.read(&req.body[0], len);
        }
        return req;
    }

    void handleClient(int clientFd) {
        // read request
        std::string raw;
        char buf[4096];
        // read until we have all headers + body
        while (true) {
            int n = recv(clientFd, buf, sizeof(buf)-1, 0);
            if (n <= 0) break;
            buf[n] = 0;
            raw += buf;
            // check if we have full headers
            if (raw.find("\r\n\r\n") != std::string::npos) {
                // check content-length
                auto cl = raw.find("Content-Length: ");
                if (cl == std::string::npos) cl = raw.find("content-length: ");
                if (cl != std::string::npos) {
                    auto end = raw.find("\r\n", cl);
                    int bodyLen = std::stoi(raw.substr(cl+16, end-(cl+16)));
                    size_t bodyStart = raw.find("\r\n\r\n") + 4;
                    if ((int)(raw.size() - bodyStart) >= bodyLen) break;
                } else break;
            }
        }

        HttpRequest req = parseRequest(raw);
        HttpResponse res;

        // CORS preflight
        if (req.method == "OPTIONS") {
            res.status = 204; res.statusText = "No Content";
            std::string resp = res.build();
            send(clientFd, resp.c_str(), resp.size(), 0);
            close(clientFd); return;
        }

        // serve static SPA
        if (req.path == "/" || req.path == "/index.html") {
            res.html(staticHtml);
            std::string resp = res.build();
            send(clientFd, resp.c_str(), resp.size(), 0);
            close(clientFd); return;
        }

        // find route
        bool found = false;
        for (auto& r : routes) {
            std::unordered_map<std::string,std::string> params;
            if (matchRoute(r, req.method, req.path, params)) {
                req.params = params;
                try { r.handler(req, res); }
                catch (std::exception& e) { res.error(500, e.what()); }
                found = true; break;
            }
        }
        if (!found) res.error(404, "Not Found");

        std::string resp = res.build();
        send(clientFd, resp.c_str(), resp.size(), 0);
        close(clientFd);
    }

public:
    void addRoute(const std::string& method, const std::string& pattern, Handler h) {
        routes.push_back({method, pattern, h});
    }

    void setStaticHtml(const std::string& html) { staticHtml = html; }

    bool listen(int port) {
        serverFd = socket(AF_INET, SOCK_STREAM, 0);
        if (serverFd < 0) return false;
        int opt = 1;
        setsockopt(serverFd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(port);
        if (bind(serverFd, (sockaddr*)&addr, sizeof(addr)) < 0) return false;
        if (::listen(serverFd, 64) < 0) return false;
        running = true;
        while (running) {
            sockaddr_in clientAddr{};
            socklen_t clen = sizeof(clientAddr);
            int clientFd = accept(serverFd, (sockaddr*)&clientAddr, &clen);
            if (clientFd < 0) continue;
            std::thread([this, clientFd]{ this->handleClient(clientFd); }).detach();
        }
        close(serverFd);
        return true;
    }

    void stop() { running = false; close(serverFd); }
};

// ═══════════════════════════════════════════════════════════════
//  Embedded HTML/CSS/JS Frontend
// ═══════════════════════════════════════════════════════════════
static std::string buildFrontend() {
    return R"HTMLEOF(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1.0">
<title>MarketOS</title>
<style>
@import url('https://fonts.googleapis.com/css2?family=Space+Mono:wght@400;700&family=Syne:wght@400;600;700;800&display=swap');
:root{
  --bg:#0b0b12;--surf:#13131e;--surf2:#1c1c2a;--border:#2a2a40;
  --accent:#00e5a0;--acc2:#7c5cfc;--acc3:#ff6b6b;--acc4:#ffd166;
  --text:#e4e4f0;--muted:#6b6b8a;
  --font:'Syne',sans-serif;--mono:'Space Mono',monospace;
}
*,*::before,*::after{box-sizing:border-box;margin:0;padding:0}
body{background:var(--bg);color:var(--text);font-family:var(--font);height:100vh;display:flex;flex-direction:column;overflow:hidden}
/* ── TOPBAR ── */
#topbar{display:flex;align-items:center;background:var(--surf);border-bottom:1px solid var(--border);height:50px;padding:0 18px;flex-shrink:0;gap:4px;z-index:50}
#logo{font-size:19px;font-weight:800;color:var(--accent);margin-right:20px;letter-spacing:-1px}
#logo span{color:var(--text)}
.tab{height:50px;padding:0 18px;background:none;border:none;border-bottom:2px solid transparent;color:var(--muted);font-family:var(--font);font-size:12px;font-weight:700;cursor:pointer;text-transform:uppercase;letter-spacing:.8px;transition:all .2s}
.tab:hover{color:var(--text)}
.tab.active{color:var(--accent);border-bottom-color:var(--accent)}
#topbar-right{margin-left:auto;display:flex;align-items:center;gap:12px;font-family:var(--mono);font-size:11px;color:var(--muted)}
.pill{background:rgba(0,229,160,.12);color:var(--accent);border:1px solid rgba(0,229,160,.3);border-radius:20px;padding:2px 10px;font-size:10px;font-weight:700;letter-spacing:1px}
/* ── STATS ── */
#statsbar{display:flex;background:var(--surf2);border-bottom:1px solid var(--border);flex-shrink:0}
.stat{flex:1;padding:10px 16px;border-right:1px solid var(--border)}
.stat:last-child{border-right:none}
.stat-lbl{font-size:9px;font-weight:700;letter-spacing:1.5px;text-transform:uppercase;color:var(--muted)}
.stat-val{font-size:22px;font-weight:800;margin-top:2px}
.g{color:var(--accent)}.p{color:var(--acc2)}.r{color:var(--acc3)}.y{color:var(--acc4)}
/* ── MAIN ── */
#content{flex:1;overflow:hidden;position:relative}
.panel{position:absolute;inset:0;display:none;flex-direction:column;overflow:hidden}
.panel.active{display:flex}
/* ── TOOLBAR ── */
.toolbar{display:flex;align-items:center;gap:8px;padding:10px 16px;background:var(--surf);border-bottom:1px solid var(--border);flex-shrink:0;flex-wrap:wrap}
.search{flex:1;min-width:180px;max-width:300px;background:var(--surf2);border:1px solid var(--border);border-radius:6px;padding:7px 12px;color:var(--text);font-family:var(--mono);font-size:12px;outline:none;transition:border .2s}
.search:focus{border-color:var(--accent)}
.search::placeholder{color:var(--muted)}
select.filter{background:var(--surf2);border:1px solid var(--border);border-radius:6px;padding:7px 10px;color:var(--text);font-family:var(--font);font-size:12px;outline:none}
.btn{display:inline-flex;align-items:center;gap:5px;padding:7px 14px;border:none;border-radius:6px;font-family:var(--font);font-size:12px;font-weight:700;cursor:pointer;transition:all .15s;white-space:nowrap}
.btn-g{background:var(--accent);color:#000}.btn-g:hover{background:#00ffc0;transform:translateY(-1px)}
.btn-r{background:var(--acc3);color:#fff}.btn-r:hover{background:#ff4444}
.btn-gh{background:var(--surf2);color:var(--text);border:1px solid var(--border)}.btn-gh:hover{border-color:var(--accent);color:var(--accent)}
.btn-p{background:var(--acc2);color:#fff}.btn-p:hover{background:#9b7cff}
.btn-y{background:var(--acc4);color:#000}.btn-y:hover{background:#ffe066}
/* ── TABLE ── */
.tbl-wrap{flex:1;overflow:auto}
table{width:100%;border-collapse:collapse;font-size:13px}
thead th{background:var(--surf2);padding:9px 14px;text-align:left;font-size:10px;font-weight:700;letter-spacing:1px;text-transform:uppercase;color:var(--muted);border-bottom:1px solid var(--border);position:sticky;top:0;z-index:5;cursor:pointer;user-select:none;white-space:nowrap}
thead th:hover{color:var(--accent)}
thead th.asc::after{content:' ↑';color:var(--accent)}
thead th.desc::after{content:' ↓';color:var(--accent)}
tbody tr{border-bottom:1px solid var(--border);transition:background .1s}
tbody tr:hover{background:var(--surf2)}
tbody td{padding:8px 14px;font-family:var(--mono);font-size:12px;vertical-align:middle}
.bc{color:var(--accent);font-size:11px;letter-spacing:.5px}
.ec{cursor:pointer;border-radius:4px;padding:3px 5px;margin:-3px -5px;display:inline-block;transition:background .15s;min-width:50px}
.ec:hover{background:rgba(255,255,255,.07);outline:1px dashed var(--border)}
.ec.editing input,.ec.editing select{background:var(--surf);border:1px solid var(--accent);border-radius:4px;color:var(--text);font-family:var(--mono);font-size:12px;padding:3px 6px;outline:none;width:100%}
.cbadge{display:inline-block;padding:2px 8px;border-radius:12px;font-size:10px;font-weight:700}
.cat-Dairy{background:rgba(124,92,252,.2);color:#9b7cff}
.cat-Bakery{background:rgba(255,209,102,.2);color:#ffd166}
.cat-Meat{background:rgba(255,107,107,.2);color:#ff8080}
.cat-Produce{background:rgba(0,229,160,.2);color:#00e5a0}
.cat-Beverages{background:rgba(100,180,255,.2);color:#64b4ff}
.cat-Frozen{background:rgba(160,220,255,.2);color:#a0dcff}
.cat-Snacks{background:rgba(255,160,80,.2);color:#ffa050}
.cat-Household{background:rgba(180,180,180,.2);color:#b0b0c0}
.cat-Other{background:rgba(140,140,160,.15);color:#9090a0}
.low{color:var(--acc3)}.med{color:var(--acc4)}.ok{color:var(--accent)}
.row-acts{display:flex;gap:5px}
.ab{padding:3px 8px;border:none;border-radius:4px;font-size:10px;font-weight:700;cursor:pointer;font-family:var(--font);transition:all .12s}
.ab-e{background:rgba(124,92,252,.2);color:var(--acc2)}.ab-e:hover{background:var(--acc2);color:#fff}
.ab-d{background:rgba(255,107,107,.15);color:var(--acc3)}.ab-d:hover{background:var(--acc3);color:#fff}
.ab-c{background:rgba(0,229,160,.15);color:var(--accent)}.ab-c:hover{background:var(--accent);color:#000}
/* ── CHECKOUT ── */
#panel-checkout{flex-direction:row}
.co-left{flex:1;display:flex;flex-direction:column;border-right:1px solid var(--border);overflow:hidden}
.co-right{width:340px;display:flex;flex-direction:column;background:var(--surf)}
.co-hdr{padding:12px 16px;background:var(--surf);border-bottom:1px solid var(--border);font-size:10px;font-weight:700;letter-spacing:2px;text-transform:uppercase;color:var(--muted);display:flex;align-items:center;justify-content:space-between}
.scan-row{display:flex;gap:8px;padding:12px 16px;background:var(--surf2);border-bottom:1px solid var(--border)}
.scan-row input{flex:1;background:var(--surf);border:1px solid var(--border);border-radius:6px;padding:8px 12px;color:var(--text);font-family:var(--mono);font-size:13px;outline:none}
.scan-row input:focus{border-color:var(--accent)}
.scan-row input::placeholder{color:var(--muted)}
.cart-wrap{flex:1;overflow-y:auto}
.cart-empty{display:flex;flex-direction:column;align-items:center;justify-content:center;height:200px;color:var(--muted);gap:8px;font-size:13px}
.cart-icon{font-size:44px;opacity:.25}
.receipt-sec{flex:1;overflow-y:auto;padding:16px}
.r-title{font-size:9px;letter-spacing:2px;text-transform:uppercase;color:var(--muted);margin-bottom:10px}
.r-line{display:flex;justify-content:space-between;padding:5px 0;border-bottom:1px solid var(--border);font-size:12px;font-family:var(--mono)}
.r-total{border-top:2px solid var(--accent);border-bottom:none;margin-top:8px;padding-top:10px;font-size:16px;font-weight:700;color:var(--accent)}
.pay-sec{padding:14px;border-top:1px solid var(--border);display:flex;flex-direction:column;gap:9px}
.pay-tabs{display:flex;background:var(--surf2);border-radius:8px;padding:3px;gap:0}
.pt{flex:1;padding:6px;border:none;border-radius:6px;background:none;color:var(--muted);font-family:var(--font);font-size:12px;font-weight:700;cursor:pointer;transition:all .2s}
.pt.active{background:var(--accent);color:#000}
.pay-inp{background:var(--surf2);border:1px solid var(--border);border-radius:6px;padding:8px 12px;color:var(--text);font-family:var(--mono);font-size:13px;outline:none;width:100%}
.pay-inp:focus{border-color:var(--acc4)}
.chg{background:rgba(0,229,160,.08);border:1px solid rgba(0,229,160,.25);border-radius:6px;padding:9px 13px;font-family:var(--mono);font-size:13px;display:none}
.qty-inp{width:46px;background:var(--surf2);border:1px solid var(--border);border-radius:4px;padding:3px 5px;color:var(--text);font-family:var(--mono);font-size:12px;text-align:center;outline:none}
.qty-inp:focus{border-color:var(--accent)}
/* ── MODAL ── */
.overlay{position:fixed;inset:0;background:rgba(0,0,0,.72);backdrop-filter:blur(4px);z-index:999;display:none;align-items:center;justify-content:center}
.overlay.open{display:flex}
.modal{background:var(--surf);border:1px solid var(--border);border-radius:12px;padding:28px;width:460px;max-width:95vw;position:relative;animation:mIn .22s ease}
@keyframes mIn{from{opacity:0;transform:translateY(-18px) scale(.96)}to{opacity:1;transform:none}}
.modal h2{font-size:18px;font-weight:800;margin-bottom:18px;color:var(--accent)}
.fg{margin-bottom:13px}
.fg label{display:block;font-size:10px;font-weight:700;letter-spacing:1px;text-transform:uppercase;color:var(--muted);margin-bottom:5px}
.fg input,.fg select{width:100%;background:var(--surf2);border:1px solid var(--border);border-radius:6px;padding:9px 12px;color:var(--text);font-family:var(--mono);font-size:13px;outline:none;transition:border .2s}
.fg input:focus,.fg select:focus{border-color:var(--accent)}
.fg input::placeholder{color:var(--muted)}
.m-acts{display:flex;justify-content:flex-end;gap:10px;margin-top:18px}
.m-close{position:absolute;top:14px;right:14px;background:none;border:none;color:var(--muted);font-size:18px;cursor:pointer;padding:4px;line-height:1}
.m-close:hover{color:var(--text)}
/* receipt modal */
#rcpt-overlay .modal{width:500px;max-height:85vh;overflow-y:auto;background:#fff;color:#111;font-family:var(--mono)}
.rp-store{font-size:22px;font-weight:700;letter-spacing:-1px;text-align:center}
.rp-sub{font-size:10px;color:#777;text-align:center;margin-top:2px}
.rp-div{border-top:2px dashed #ccc;margin:12px 0}
.rp table{width:100%;border-collapse:collapse}
.rp th{font-size:9px;text-align:left;padding:3px 0;border-bottom:1px solid #ddd;color:#555}
.rp td{padding:5px 0;font-size:11px;vertical-align:top}
.rp-grand{font-size:17px;font-weight:700;display:flex;justify-content:space-between;padding:4px 0}
.rp-row{display:flex;justify-content:space-between;padding:3px 0;font-size:12px}
.rp-footer{text-align:center;font-size:10px;color:#888;margin-top:12px;border-top:1px dashed #ccc;padding-top:10px}
/* toast */
#toasts{position:fixed;bottom:18px;right:18px;z-index:9999;display:flex;flex-direction:column;gap:7px}
.toast{background:var(--surf2);border:1px solid var(--border);border-radius:8px;padding:9px 14px;font-size:12px;animation:tIn .28s ease;max-width:270px;display:flex;align-items:center;gap:7px;box-shadow:0 8px 24px rgba(0,0,0,.5)}
.toast.ok{border-left:3px solid var(--accent)}.toast.er{border-left:3px solid var(--acc3)}.toast.in{border-left:3px solid var(--acc2)}
@keyframes tIn{from{opacity:0;transform:translateX(18px)}to{opacity:1;transform:none}}
/* scrollbar */
::-webkit-scrollbar{width:6px;height:6px}::-webkit-scrollbar-track{background:transparent}::-webkit-scrollbar-thumb{background:var(--border);border-radius:3px}
.two-col{display:grid;grid-template-columns:1fr 1fr;gap:12px}
/* dashboard grid */
#panel-dash{flex-direction:column;overflow-y:auto}
.dash-body{padding:20px;display:grid;grid-template-columns:repeat(auto-fill,minmax(280px,1fr));gap:16px;align-content:start}
.dash-card{background:var(--surf);border:1px solid var(--border);border-radius:10px;padding:20px}
.dash-card h3{font-size:11px;font-weight:700;letter-spacing:1.5px;text-transform:uppercase;color:var(--muted);margin-bottom:14px}
.dash-list li{font-size:12px;font-family:var(--mono);padding:5px 0;border-bottom:1px solid var(--border);display:flex;justify-content:space-between;list-style:none}
.dash-list li:last-child{border-bottom:none}
</style>
</head>
<body>
<!-- TOPBAR -->
<div id="topbar">
  <div id="logo">▦ <span>Market</span>OS</div>
  <button class="tab active" onclick="showPanel('dash')">⊟ Dashboard</button>
  <button class="tab" onclick="showPanel('inventory')">⊞ Inventory</button>
  <button class="tab" onclick="showPanel('checkout')">⊡ Checkout</button>
  <div id="topbar-right">
    <span id="api-status">Connecting…</span>
    <span class="pill">LIVE</span>
  </div>
</div>
<!-- STATS -->
<div id="statsbar">
  <div class="stat"><div class="stat-lbl">Products</div><div class="stat-val g" id="st-prod">—</div></div>
  <div class="stat"><div class="stat-lbl">Total Units</div><div class="stat-val p" id="st-units">—</div></div>
  <div class="stat"><div class="stat-lbl">Low Stock (≤5)</div><div class="stat-val r" id="st-low">—</div></div>
  <div class="stat"><div class="stat-lbl">Inventory Value</div><div class="stat-val y" id="st-val">—</div></div>
  <div class="stat"><div class="stat-lbl">Cart Items</div><div class="stat-val g" id="st-cart">0</div></div>
</div>
<!-- CONTENT -->
<div id="content">

<!-- DASHBOARD -->
<div class="panel active" id="panel-dash">
  <div class="dash-body">
    <div class="dash-card">
      <h3>Low Stock Alert</h3>
      <ul class="dash-list" id="dash-low"><li style="color:var(--muted)">Loading…</li></ul>
    </div>
    <div class="dash-card">
      <h3>Categories</h3>
      <ul class="dash-list" id="dash-cats"><li style="color:var(--muted)">Loading…</li></ul>
    </div>
    <div class="dash-card">
      <h3>Most Stocked</h3>
      <ul class="dash-list" id="dash-top"><li style="color:var(--muted)">Loading…</li></ul>
    </div>
    <div class="dash-card" style="grid-column:1/-1">
      <h3>Quick Actions</h3>
      <div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:4px">
        <button class="btn btn-g" onclick="showPanel('inventory');openAddModal()">+ Add Product</button>
        <button class="btn btn-p" onclick="showPanel('checkout')">Start Checkout</button>
        <button class="btn btn-gh" onclick="loadInventory()">↻ Refresh Data</button>
      </div>
    </div>
  </div>
</div>

<!-- INVENTORY -->
<div class="panel" id="panel-inventory">
  <div class="toolbar">
    <input class="search" id="inv-search" placeholder="🔍 Search name or barcode…" oninput="renderTable()">
    <select class="filter" id="cat-filter" onchange="renderTable()">
      <option value="">All Categories</option>
      <option>Dairy</option><option>Bakery</option><option>Meat</option>
      <option>Produce</option><option>Beverages</option><option>Frozen</option>
      <option>Snacks</option><option>Household</option><option>Other</option>
    </select>
    <button class="btn btn-g" onclick="openAddModal()">+ Add Product</button>
    <button class="btn btn-gh" onclick="loadInventory()">↻ Refresh</button>
    <button class="btn btn-gh" onclick="exportCSV()">↓ CSV</button>
  </div>
  <div class="tbl-wrap">
    <table id="inv-table">
      <thead><tr>
        <th onclick="sortBy('barcode')">Barcode</th>
        <th onclick="sortBy('name')">Name</th>
        <th onclick="sortBy('category')">Category</th>
        <th onclick="sortBy('price')">Price</th>
        <th onclick="sortBy('quantity')">Stock</th>
        <th>Actions</th>
      </tr></thead>
      <tbody id="inv-body"></tbody>
    </table>
  </div>
</div>

<!-- CHECKOUT -->
<div class="panel" id="panel-checkout">
  <div class="co-left">
    <div class="co-hdr"><span>Shopping Cart</span><button class="btn btn-gh" style="font-size:11px;padding:3px 9px" onclick="clearCart()">Clear</button></div>
    <div class="scan-row">
      <input id="scan-in" placeholder="Barcode or product name…" onkeydown="if(event.key==='Enter')addScan()">
      <input id="scan-qty" type="number" min="1" value="1" style="width:58px;background:var(--surf2);border:1px solid var(--border);border-radius:6px;padding:8px;color:var(--text);font-family:var(--mono);font-size:13px;text-align:center;outline:none">
      <button class="btn btn-g" onclick="addScan()">Add</button>
    </div>
    <div class="cart-wrap">
      <div id="cart-empty" class="cart-empty"><div class="cart-icon">🛒</div><div>Cart is empty — scan a barcode</div></div>
      <table id="cart-tbl" style="display:none">
        <thead><tr><th>Product</th><th>Barcode</th><th>Qty</th><th>Unit $</th><th>Subtotal</th><th></th></tr></thead>
        <tbody id="cart-body"></tbody>
      </table>
    </div>
  </div>
  <div class="co-right">
    <div class="co-hdr">Receipt & Payment</div>
    <div class="receipt-sec"><div class="r-title">Order Summary</div><div id="r-lines"></div></div>
    <div class="pay-sec">
      <div class="pay-tabs">
        <button class="pt active" id="pt-cash" onclick="setPay('cash')">💵 Cash</button>
        <button class="pt" id="pt-card" onclick="setPay('card')">💳 Card</button>
      </div>
      <div id="sec-cash">
        <input class="pay-inp" id="cash-in" type="number" placeholder="Amount tendered ($)" oninput="calcChange()" min="0" step="0.01">
        <div class="chg" id="chg-out"></div>
      </div>
      <div id="sec-card" style="display:none">
        <input class="pay-inp" id="card-no" placeholder="Card number (16 digits)" maxlength="19" oninput="fmtCard(this)">
      </div>
      <button class="btn btn-g" style="width:100%;justify-content:center;padding:11px" onclick="processPayment()">⚡ Process Payment</button>
    </div>
  </div>
</div>

</div><!-- #content -->

<!-- ADD/EDIT MODAL -->
<div class="overlay" id="prod-overlay">
  <div class="modal">
    <button class="m-close" onclick="closeOverlay('prod-overlay')">✕</button>
    <h2 id="m-title">Add Product</h2>
    <input type="hidden" id="m-bc">
    <div class="fg"><label>Product Name</label><input id="f-name" placeholder="e.g. Whole Milk 1L"></div>
    <div class="two-col">
      <div class="fg"><label>Category</label>
        <select id="f-cat"><option>Dairy</option><option>Bakery</option><option>Meat</option><option>Produce</option><option>Beverages</option><option>Frozen</option><option>Snacks</option><option>Household</option><option>Other</option></select>
      </div>
      <div class="fg"><label>Price ($)</label><input id="f-price" type="number" min="0" step="0.01" placeholder="0.00"></div>
      <div class="fg"><label>Quantity</label><input id="f-qty" type="number" min="0" placeholder="0"></div>
      <div class="fg"><label>Barcode (auto)</label><input id="f-bcshow" disabled style="opacity:.5"></div>
    </div>
    <div class="m-acts">
      <button class="btn btn-gh" onclick="closeOverlay('prod-overlay')">Cancel</button>
      <button class="btn btn-g" onclick="saveProduct()">Save</button>
    </div>
  </div>
</div>

<!-- CONFIRM DELETE -->
<div class="overlay" id="del-overlay">
  <div class="modal" style="width:340px">
    <h2 style="color:var(--acc3)">Confirm Delete</h2>
    <p id="del-msg" style="font-size:13px;color:var(--muted);margin-bottom:18px"></p>
    <div class="m-acts">
      <button class="btn btn-gh" onclick="closeOverlay('del-overlay')">Cancel</button>
      <button class="btn btn-r" id="del-ok">Delete</button>
    </div>
  </div>
</div>

<!-- RECEIPT MODAL -->
<div class="overlay" id="rcpt-overlay">
  <div class="modal">
    <button class="m-close" onclick="closeOverlay('rcpt-overlay');clearCart()" style="color:#666">✕</button>
    <div id="rcpt-content" class="rp"></div>
    <div style="display:flex;justify-content:flex-end;gap:10px;margin-top:14px">
      <button class="btn" style="background:#eee;color:#333;border:1px solid #ccc" onclick="window.print()">🖨 Print</button>
      <button class="btn btn-g" onclick="closeOverlay('rcpt-overlay');clearCart()">Done</button>
    </div>
  </div>
</div>

<!-- TOASTS -->
<div id="toasts"></div>

<script>
// ─── STATE ──────────────────────────────────────────────
let products = [];
let cart     = [];
let payMode  = 'cash';
let sortCol  = 'barcode', sortDir = 1;
const API    = '';  // same origin

// ─── API HELPERS ────────────────────────────────────────
async function api(method, path, body) {
  try {
    const opts = { method, headers:{'Content-Type':'application/json'} };
    if (body) opts.body = JSON.stringify(body);
    const r = await fetch(API + path, opts);
    return await r.json();
  } catch(e) {
    toast('Backend unreachable', 'er');
    return null;
  }
}
const GET    = p       => api('GET',    p);
const POST   = (p,b)   => api('POST',   p, b);
const PUT    = (p,b)   => api('PUT',    p, b);
const DELETE = p       => api('DELETE', p);

// ─── LOAD & POLL ────────────────────────────────────────
async function loadInventory() {
  const data = await GET('/api/products');
  if (!data) return;
  products = data;
  renderTable();
  updateStats();
  updateDash();
  document.getElementById('api-status').textContent = '● Connected';
}

setInterval(loadInventory, 5000);  // poll every 5s for real-time sync
loadInventory();

// ─── STATS ──────────────────────────────────────────────
function updateStats() {
  const units = products.reduce((s,p)=>s+p.quantity,0);
  const low   = products.filter(p=>p.quantity<=5).length;
  const val   = products.reduce((s,p)=>s+p.price*p.quantity,0);
  document.getElementById('st-prod').textContent  = products.length;
  document.getElementById('st-units').textContent = units;
  document.getElementById('st-low').textContent   = low;
  document.getElementById('st-val').textContent   = '$'+val.toFixed(2);
  document.getElementById('st-cart').textContent  = cart.reduce((s,i)=>s+i.qty,0);
}

// ─── DASHBOARD ──────────────────────────────────────────
function updateDash() {
  // low stock
  const low = [...products].filter(p=>p.quantity<=10).sort((a,b)=>a.quantity-b.quantity).slice(0,6);
  document.getElementById('dash-low').innerHTML = low.length
    ? low.map(p=>`<li><span>${p.name}</span><span class="${p.quantity<=5?'r':'y'}">${p.quantity} left</span></li>`).join('')
    : '<li style="color:var(--muted)">All products well stocked ✓</li>';
  // categories
  const cats = {};
  products.forEach(p=>{ cats[p.category]=(cats[p.category]||0)+1; });
  document.getElementById('dash-cats').innerHTML = Object.entries(cats).sort((a,b)=>b[1]-a[1])
    .map(([c,n])=>`<li><span>${c}</span><span class="g">${n}</span></li>`).join('') || '<li style="color:var(--muted)">No data</li>';
  // top stocked
  const top = [...products].sort((a,b)=>b.quantity-a.quantity).slice(0,6);
  document.getElementById('dash-top').innerHTML = top
    .map(p=>`<li><span>${p.name}</span><span class="p">${p.quantity}</span></li>`).join('') || '<li style="color:var(--muted)">No data</li>';
}

// ─── TABLE ──────────────────────────────────────────────
function sortBy(col) {
  if(sortCol===col) sortDir*=-1; else { sortCol=col; sortDir=1; }
  document.querySelectorAll('#inv-table thead th').forEach(th=>th.classList.remove('asc','desc'));
  const map = ['barcode','name','category','price','quantity'];
  const idx = map.indexOf(col);
  if(idx>=0) document.querySelectorAll('#inv-table thead th')[idx].classList.add(sortDir===1?'asc':'desc');
  renderTable();
}

function renderTable() {
  const q   = document.getElementById('inv-search').value.toLowerCase();
  const cat = document.getElementById('cat-filter').value;
  let list  = products.filter(p=>{
    const mq = !q || p.name.toLowerCase().includes(q) || String(p.barcode).includes(q);
    const mc = !cat || p.category===cat;
    return mq&&mc;
  });
  list.sort((a,b)=>{
    let va=a[sortCol], vb=b[sortCol];
    if(typeof va==='string'){va=va.toLowerCase();vb=vb.toLowerCase();}
    return va<vb?-sortDir:va>vb?sortDir:0;
  });
  const tbody = document.getElementById('inv-body');
  tbody.innerHTML = '';
  if(!list.length){tbody.innerHTML='<tr><td colspan="6" style="text-align:center;color:var(--muted);padding:40px">No products found</td></tr>';return;}
  list.forEach(p=>{
    const sc = p.quantity<=5?'low':p.quantity<=15?'med':'ok';
    const tr = document.createElement('tr');
    tr.innerHTML=`
      <td class="bc">${p.barcode}</td>
      <td><span class="ec" ondblclick="inlineEdit(this,'name',${p.barcode})">${esc(p.name)}</span></td>
      <td><span class="ec" ondblclick="inlineEditSel(this,'category',${p.barcode})"><span class="cbadge cat-${p.category}">${p.category}</span></span></td>
      <td><span class="ec" ondblclick="inlineEdit(this,'price',${p.barcode})">$${p.price.toFixed(2)}</span></td>
      <td><span class="ec ${sc}" ondblclick="inlineEdit(this,'quantity',${p.barcode})">${p.quantity}</span></td>
      <td><div class="row-acts">
        <button class="ab ab-e" onclick="openEditModal(${p.barcode})">Edit</button>
        <button class="ab ab-c" onclick="quickCart(${p.barcode})">+Cart</button>
        <button class="ab ab-d" onclick="confirmDel(${p.barcode})">Del</button>
      </div></td>`;
    tbody.appendChild(tr);
  });
}

// ─── INLINE EDIT ────────────────────────────────────────
function findProduct(bc) { return products.find(p=>p.barcode===bc); }

async function commitEdit(bc) {
  const p = findProduct(bc);
  if(!p) return;
  await PUT('/api/products/'+bc, {name:p.name,category:p.category,price:p.price,quantity:p.quantity});
  await loadInventory();
  toast('Updated','ok');
}

function inlineEdit(span, field, bc) {
  const p = findProduct(bc); if(!p) return;
  const val = field==='price'?p.price:p[field];
  const td = span.parentElement;
  td.classList.add('editing');
  const inp = document.createElement('input');
  inp.type = (field==='price'||field==='quantity')?'number':'text';
  inp.value = val;
  if(field==='price'){inp.step='.01';inp.min='0';}
  if(field==='quantity'){inp.min='0';inp.step='1';}
  td.innerHTML='';td.appendChild(inp);inp.focus();inp.select();
  const commit=()=>{
    const v=inp.value.trim();if(!v){renderTable();return;}
    if(field==='price') p.price=parseFloat(v)||0;
    else if(field==='quantity') p.quantity=parseInt(v)||0;
    else p[field]=v;
    commitEdit(bc);
  };
  inp.addEventListener('keydown',e=>{if(e.key==='Enter')commit();if(e.key==='Escape')renderTable();});
  inp.addEventListener('blur',commit);
}

function inlineEditSel(span, field, bc) {
  const p = findProduct(bc); if(!p) return;
  const td = span.parentElement;
  td.classList.add('editing');
  const cats=['Dairy','Bakery','Meat','Produce','Beverages','Frozen','Snacks','Household','Other'];
  const sel=document.createElement('select');
  cats.forEach(c=>{const o=document.createElement('option');o.value=o.textContent=c;if(c===p[field])o.selected=true;sel.appendChild(o);});
  td.innerHTML='';td.appendChild(sel);sel.focus();
  const commit=()=>{p[field]=sel.value;commitEdit(bc);};
  sel.addEventListener('change',commit);
  sel.addEventListener('blur',commit);
  sel.addEventListener('keydown',e=>{if(e.key==='Escape')renderTable();});
}

// ─── ADD/EDIT MODAL ─────────────────────────────────────
function openAddModal() {
  document.getElementById('m-title').textContent='Add Product';
  document.getElementById('m-bc').value='';
  document.getElementById('f-name').value='';
  document.getElementById('f-cat').value='Dairy';
  document.getElementById('f-price').value='';
  document.getElementById('f-qty').value='';
  document.getElementById('f-bcshow').value='Auto-generated';
  openOverlay('prod-overlay');
  setTimeout(()=>document.getElementById('f-name').focus(),80);
}

function openEditModal(bc) {
  const p=findProduct(bc); if(!p) return;
  document.getElementById('m-title').textContent='Edit Product';
  document.getElementById('m-bc').value=bc;
  document.getElementById('f-name').value=p.name;
  document.getElementById('f-cat').value=p.category;
  document.getElementById('f-price').value=p.price;
  document.getElementById('f-qty').value=p.quantity;
  document.getElementById('f-bcshow').value=bc;
  openOverlay('prod-overlay');
  setTimeout(()=>document.getElementById('f-name').focus(),80);
}

async function saveProduct() {
  const name  = document.getElementById('f-name').value.trim();
  const cat   = document.getElementById('f-cat').value;
  const price = parseFloat(document.getElementById('f-price').value);
  const qty   = parseInt(document.getElementById('f-qty').value);
  const editBc= document.getElementById('m-bc').value;
  if(!name){toast('Name required','er');return;}
  if(isNaN(price)||price<0){toast('Valid price required','er');return;}
  if(isNaN(qty)||qty<0){toast('Valid quantity required','er');return;}
  if(editBc) {
    const r = await PUT('/api/products/'+editBc,{name,category:cat,price,quantity:qty});
    if(r&&r.success) toast('Product updated','ok');
    else toast(r&&r.error||'Error','er');
  } else {
    const r = await POST('/api/products',{name,category:cat,price,quantity:qty});
    if(r&&r.barcode) toast('Added — Barcode: '+r.barcode,'ok');
    else toast(r&&r.error||'Error','er');
  }
  closeOverlay('prod-overlay');
  await loadInventory();
}

// ─── DELETE ─────────────────────────────────────────────
function confirmDel(bc) {
  const p=findProduct(bc); if(!p) return;
  document.getElementById('del-msg').textContent=`Delete "${p.name}" (${bc})?`;
  document.getElementById('del-ok').onclick=async()=>{
    const r=await DELETE('/api/products/'+bc);
    if(r&&r.success) toast('Deleted','in');
    else toast('Error','er');
    closeOverlay('del-overlay');
    await loadInventory();
  };
  openOverlay('del-overlay');
}

// ─── CART ───────────────────────────────────────────────
async function addScan() {
  const raw = document.getElementById('scan-in').value.trim();
  const qty = parseInt(document.getElementById('scan-qty').value)||1;
  if(!raw) return;
  let p=null;
  const bcn=parseInt(raw);
  if(!isNaN(bcn)) p=findProduct(bcn);
  if(!p) p=products.find(x=>x.name.toLowerCase().includes(raw.toLowerCase()));
  if(!p){toast('Product not found','er');return;}
  addToCart(p.barcode,qty);
  document.getElementById('scan-in').value='';
  document.getElementById('scan-qty').value=1;
  document.getElementById('scan-in').focus();
}

function addToCart(bc,qty=1) {
  const p=findProduct(bc); if(!p){toast('Not found','er');return;}
  if(p.quantity<qty){toast(`Only ${p.quantity} in stock`,'er');return;}
  const ex=cart.find(i=>i.barcode===bc);
  if(ex){
    if(p.quantity<ex.qty+qty){toast(`Only ${p.quantity} in stock`,'er');return;}
    ex.qty+=qty;
  } else {
    cart.push({barcode:bc,name:p.name,unitPrice:p.price,qty});
  }
  renderCart();renderReceipt();updateStats();
  toast(p.name+' added','ok');
}

function removeFromCart(bc) {
  cart=cart.filter(i=>i.barcode!==bc);
  renderCart();renderReceipt();updateStats();
}

function updateQty(bc,v) {
  const p=findProduct(bc);const item=cart.find(i=>i.barcode===bc);
  if(!item||!p) return;
  if(v<1){removeFromCart(bc);return;}
  if(v>p.quantity){toast(`Only ${p.quantity} in stock`,'er');return;}
  item.qty=v;renderCart();renderReceipt();updateStats();
}

function clearCart() {
  cart=[];renderCart();renderReceipt();updateStats();
  document.getElementById('cash-in').value='';
  document.getElementById('chg-out').style.display='none';
}

function cartTotal(){return cart.reduce((s,i)=>s+i.unitPrice*i.qty,0);}

function renderCart() {
  const empty=document.getElementById('cart-empty');
  const tbl=document.getElementById('cart-tbl');
  if(!cart.length){empty.style.display='flex';tbl.style.display='none';return;}
  empty.style.display='none';tbl.style.display='';
  const tbody=document.getElementById('cart-body');tbody.innerHTML='';
  cart.forEach(item=>{
    const tr=document.createElement('tr');
    tr.innerHTML=`<td>${esc(item.name)}</td><td class="bc">${item.barcode}</td>
      <td><input class="qty-inp" type="number" min="1" value="${item.qty}" onchange="updateQty(${item.barcode},parseInt(this.value))"></td>
      <td>$${item.unitPrice.toFixed(2)}</td>
      <td style="color:var(--accent)">$${(item.unitPrice*item.qty).toFixed(2)}</td>
      <td><button class="ab ab-d" onclick="removeFromCart(${item.barcode})">✕</button></td>`;
    tbody.appendChild(tr);
  });
}

function renderReceipt() {
  const c=document.getElementById('r-lines');c.innerHTML='';
  cart.forEach(i=>{
    const d=document.createElement('div');d.className='r-line';
    d.innerHTML=`<span>${esc(i.name)} ×${i.qty}</span><span>$${(i.unitPrice*i.qty).toFixed(2)}</span>`;
    c.appendChild(d);
  });
  const t=document.createElement('div');t.className='r-line r-total';
  t.innerHTML=`<span>TOTAL</span><span>$${cartTotal().toFixed(2)}</span>`;
  c.appendChild(t);
  calcChange();
}

// ─── PAYMENT ────────────────────────────────────────────
function setPay(m) {
  payMode=m;
  document.getElementById('pt-cash').classList.toggle('active',m==='cash');
  document.getElementById('pt-card').classList.toggle('active',m==='card');
  document.getElementById('sec-cash').style.display=m==='cash'?'':'none';
  document.getElementById('sec-card').style.display=m==='card'?'':'none';
}

function calcChange() {
  const t=parseFloat(document.getElementById('cash-in').value);
  const total=cartTotal();
  const d=document.getElementById('chg-out');
  if(!isNaN(t)&&t>0){
    d.style.display='';
    const ch=t-total;
    if(ch<0){d.textContent=`⚠ Short by $${Math.abs(ch).toFixed(2)}`;d.style.color='var(--acc3)';}
    else{d.textContent=`Change: $${ch.toFixed(2)}`;d.style.color='var(--accent)';}
  } else d.style.display='none';
}

function fmtCard(inp){
  let v=inp.value.replace(/\D/g,'').substring(0,16);
  inp.value=v.replace(/(.{4})/g,'$1 ').trim();
}

async function processPayment() {
  if(!cart.length){toast('Cart is empty','er');return;}
  const total=cartTotal();
  let tendered=total,change=0;
  if(payMode==='cash'){
    tendered=parseFloat(document.getElementById('cash-in').value);
    if(isNaN(tendered)||tendered<total){toast(`Need $${total.toFixed(2)}`,'er');return;}
    change=tendered-total;
  } else {
    const card=document.getElementById('card-no').value.replace(/\s/g,'');
    if(card.length!==16||isNaN(parseInt(card))){toast('Invalid card (16 digits)','er');return;}
    toast('Processing card…','in');
    await new Promise(r=>setTimeout(r,1200));
  }
  // POST checkout to backend
  const items=cart.map(i=>({barcode:i.barcode,quantity:i.qty}));
  const r=await POST('/api/checkout',{items});
  if(!r||!r.success){toast(r&&r.error||'Checkout failed','er');return;}
  await loadInventory();
  showReceipt(payMode==='cash'?'Cash':'Card',tendered,change,r.receipt||[]);
}

function showReceipt(method,tendered,change,receiptItems) {
  const now=new Date();
  const ds=now.toLocaleDateString('en-US',{year:'numeric',month:'long',day:'numeric'});
  const ts=now.toLocaleTimeString('en-US');
  const total=cart.reduce((s,i)=>s+i.unitPrice*i.qty,0);
  const rows=cart.map(i=>`<tr>
    <td>${esc(i.name)}</td><td style="color:#555;font-size:10px">${i.barcode}</td>
    <td style="text-align:center">${i.qty}</td>
    <td style="text-align:right">$${i.unitPrice.toFixed(2)}</td>
    <td style="text-align:right;font-weight:700">$${(i.unitPrice*i.qty).toFixed(2)}</td></tr>`).join('');
  const payRow=method==='Cash'
    ?`<div class="rp-row"><span>Cash</span><span>$${tendered.toFixed(2)}</span></div><div class="rp-row"><span>Change</span><span>$${change.toFixed(2)}</span></div>`
    :`<div class="rp-row"><span>Card</span><span style="color:green">APPROVED ✓</span></div>`;
  document.getElementById('rcpt-content').innerHTML=`
    <div class="rp-store">▦ MarketOS</div>
    <div class="rp-sub">Supermarket Receipt</div>
    <div class="rp-sub">${ds} | ${ts}</div>
    <div class="rp-div"></div>
    <table><thead><tr><th>PRODUCT</th><th>BARCODE</th><th style="text-align:center">QTY</th><th style="text-align:right">PRICE</th><th style="text-align:right">SUBTOTAL</th></tr></thead><tbody>${rows}</tbody></table>
    <div class="rp-div"></div>
    <div class="rp-grand"><span>TOTAL</span><span>$${total.toFixed(2)}</span></div>
    ${payRow}
    <div class="rp-row"><span>Method</span><span>${method}</span></div>
    <div class="rp-footer">Thank you for shopping with us!<br>Please come again ✦</div>`;
  openOverlay('rcpt-overlay');
}

function quickCart(bc){showPanel('checkout');setTimeout(()=>addToCart(bc,1),100);}

// ─── EXPORT ─────────────────────────────────────────────
function exportCSV() {
  const rows=products.map(p=>`${p.barcode},"${p.name}",${p.category},${p.price},${p.quantity}`);
  const csv='barcode,name,category,price,quantity\n'+rows.join('\n');
  const a=document.createElement('a');
  a.href='data:text/csv;charset=utf-8,'+encodeURIComponent(csv);
  a.download='inventory.csv';a.click();
  toast('Exported','ok');
}

// ─── UI HELPERS ─────────────────────────────────────────
function showPanel(name) {
  document.querySelectorAll('.panel').forEach(p=>p.classList.remove('active'));
  document.querySelectorAll('.tab').forEach(t=>t.classList.remove('active'));
  document.getElementById('panel-'+name).classList.add('active');
  const idx={dash:0,inventory:1,checkout:2}[name]||0;
  document.querySelectorAll('.tab')[idx].classList.add('active');
  if(name==='checkout') setTimeout(()=>document.getElementById('scan-in').focus(),60);
}

function openOverlay(id){document.getElementById(id).classList.add('open');}
function closeOverlay(id){document.getElementById(id).classList.remove('open');}
document.querySelectorAll('.overlay').forEach(o=>o.addEventListener('click',e=>{if(e.target===o)o.classList.remove('open');}));
document.addEventListener('keydown',e=>{
  if(e.ctrlKey&&e.key==='n'){e.preventDefault();openAddModal();}
  if(e.key==='Escape') document.querySelectorAll('.overlay.open').forEach(o=>o.classList.remove('open'));
});

function toast(msg,type='ok'){
  const icons={ok:'✓',er:'✕',in:'ℹ'};
  const el=document.createElement('div');
  el.className=`toast ${type}`;
  el.innerHTML=`<span>${icons[type]}</span><span>${msg}</span>`;
  document.getElementById('toasts').appendChild(el);
  setTimeout(()=>el.remove(),3200);
}

function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');}
</script>
</body>
</html>
)HTMLEOF";
}

// ═══════════════════════════════════════════════════════════════
//  API Handlers
// ═══════════════════════════════════════════════════════════════
static std::string escapeJson(const std::string& s) {
    std::string out;
    for (char c : s) {
        if      (c=='"')  out += "\\\"";
        else if (c=='\\') out += "\\\\";
        else if (c=='\n') out += "\\n";
        else if (c=='\r') out += "\\r";
        else              out += c;
    }
    return out;
}

static std::string productsToJsonStr(const std::vector<Product>& products) {
    std::ostringstream o;
    o << "[";
    for (size_t i=0; i<products.size(); i++) {
        const auto& p = products[i];
        o << "{\"barcode\":" << p.barcode
          << ",\"name\":\""  << escapeJson(p.name) << "\""
          << ",\"category\":\"" << escapeJson(p.category) << "\""
          << ",\"price\":"   << std::fixed << std::setprecision(2) << p.price
          << ",\"quantity\":" << p.quantity << "}";
        if (i+1 < products.size()) o << ",";
    }
    o << "]";
    return o.str();
}

void registerRoutes(HttpServer& srv, Database& db) {

    // GET /api/products
    srv.addRoute("GET", "/api/products", [&db](const HttpRequest&, HttpResponse& res) {
        std::lock_guard<std::mutex> lock(db.mtx);
        res.json(productsToJsonStr(db.products));
    });

    // GET /api/products/:id
    srv.addRoute("GET", "/api/products/:id", [&db](const HttpRequest& req, HttpResponse& res) {
        long long bc = std::stoll(req.params.at("id"));
        std::lock_guard<std::mutex> lock(db.mtx);
        Product* p = db.findByBarcode(bc);
        if (!p) { res.error(404, "Not found"); return; }
        Json j = productToJson(*p);
        res.json(j.dump());
    });

    // POST /api/products
    srv.addRoute("POST", "/api/products", [&db](const HttpRequest& req, HttpResponse& res) {
        Json body = parseJson(req.body);
        std::string name = body["name"].asString();
        std::string cat  = body["category"].asString();
        double price     = body["price"].asDouble();
        int qty          = (int)body["quantity"].asLong();
        if (name.empty()) { res.error(400, "Name required"); return; }
        long long bc;
        std::lock_guard<std::mutex> lock(db.mtx);
        db.addProduct(name, cat, price, qty, bc);
        res.json("{\"success\":true,\"barcode\":" + std::to_string(bc) + "}");
    });

    // PUT /api/products/:id
    srv.addRoute("PUT", "/api/products/:id", [&db](const HttpRequest& req, HttpResponse& res) {
        long long bc = std::stoll(req.params.at("id"));
        Json body = parseJson(req.body);
        std::string name = body["name"].asString();
        std::string cat  = body["category"].asString();
        double price     = body["price"].asDouble();
        int qty          = (int)body["quantity"].asLong();
        std::lock_guard<std::mutex> lock(db.mtx);
        bool ok = db.updateProduct(bc, name, cat, price, qty);
        if (!ok) { res.error(404, "Not found"); return; }
        res.json("{\"success\":true}");
    });

    // DELETE /api/products/:id
    srv.addRoute("DELETE", "/api/products/:id", [&db](const HttpRequest& req, HttpResponse& res) {
        long long bc = std::stoll(req.params.at("id"));
        std::lock_guard<std::mutex> lock(db.mtx);
        bool ok = db.removeProduct(bc);
        if (!ok) { res.error(404, "Not found"); return; }
        res.json("{\"success\":true}");
    });

    // POST /api/checkout
    srv.addRoute("POST", "/api/checkout", [&db](const HttpRequest& req, HttpResponse& res) {
        Json body = parseJson(req.body);
        if (!body.has("items")) { res.error(400,"No items"); return; }

        std::lock_guard<std::mutex> lock(db.mtx);

        // Validate all items first
        for (auto& item : body["items"].arr) {
            long long bc = item["barcode"].asLong();
            int qty      = (int)item["quantity"].asLong();
            Product* p   = db.findByBarcode(bc);
            if (!p) { res.error(400, "Product not found: " + std::to_string(bc)); return; }
            if (p->quantity < qty) {
                res.error(400, "Insufficient stock for: " + p->name);
                return;
            }
        }

        // Commit
        Json receipt = Json::array();
        for (auto& item : body["items"].arr) {
            long long bc = item["barcode"].asLong();
            int qty      = (int)item["quantity"].asLong();
            Product* p   = db.findByBarcode(bc);
            Json ri = Json::object();
            ri["barcode"]   = Json(bc);
            ri["name"]      = Json(p->name);
            ri["qty"]       = Json((long long)qty);
            ri["unitPrice"] = Json(p->price);
            ri["subtotal"]  = Json(p->price * qty);
            receipt.push(ri);
            p->quantity -= qty;
        }
        db.save();

        Json resp = Json::object();
        resp["success"] = Json(true);
        resp["receipt"] = receipt;
        res.json(resp.dump());
    });

    // GET /api/stats
    srv.addRoute("GET", "/api/stats", [&db](const HttpRequest&, HttpResponse& res) {
        std::lock_guard<std::mutex> lock(db.mtx);
        int total=0, low=0; double val=0;
        for (auto& p : db.products) {
            total += p.quantity;
            if (p.quantity <= 5) low++;
            val += p.price * p.quantity;
        }
        std::ostringstream o;
        o << "{\"products\":" << db.products.size()
          << ",\"totalUnits\":" << total
          << ",\"lowStock\":" << low
          << ",\"inventoryValue\":" << std::fixed << std::setprecision(2) << val << "}";
        res.json(o.str());
    });
}

// ═══════════════════════════════════════════════════════════════
//  main
// ═══════════════════════════════════════════════════════════════
int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);  // ignore broken pipe

    int port = 8080;
    if (argc > 1) port = std::atoi(argv[1]);

    std::string dbPath = "inventory.json";
    if (argc > 2) dbPath = argv[2];

    Database db;
    std::cout << "═══════════════════════════════════════\n";
    std::cout << "  MarketOS — Supermarket System\n";
    std::cout << "═══════════════════════════════════════\n";
    std::cout << "  Loading database: " << dbPath << "\n";
    db.load(dbPath);
    std::cout << "  Products loaded : " << db.products.size() << "\n";

    HttpServer srv;
    registerRoutes(srv, db);
    srv.setStaticHtml(buildFrontend());

    std::cout << "  Server starting  on port " << port << "\n";
    std::cout << "═══════════════════════════════════════\n";
    std::cout << "\n  ➜  Open: http://localhost:" << port << "\n\n";
    std::cout << "  Press Ctrl+C to stop.\n\n";

    srv.listen(port);
    return 0;
}
