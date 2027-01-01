// REST handlers: MEMORY R/W / BATCH / STRUCT / WINDOW / FREEZE / DUMP
// Moved verbatim from NetServer::dispatch() (stage 3); only `return resp;` became `return true;`.
#include "handlers.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "vfs_save.hpp"
#include "console_io.hpp"
#include "selftest.hpp"
#include "ftp_server.hpp"
#include "webui.hpp"
#include <signal.h>
#include <ps5/kernel.h>
#include <map>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <regex.h>

namespace ps5mod {

// Returns true when it answered the request (resp is filled in), false when the route is not one of its own.
bool handle_mem(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && req.path == "/mem/read") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        size_t len = static_cast<size_t>(std::min<uint64_t>(jbody.u64("len", 16), 4 * 1024 * 1024));
        std::vector<uint8_t> buf(len);
        std::string err;
        MemEngine::set_device_reads(jbody.boolean("allow_device", false));
        bool rd_ok = MemEngine::instance().read_mem(pid, addr, buf.data(), len, err);
        MemEngine::set_device_reads(false);
        if (!rd_ok) {
            resp.body = err_resp("E_MEM_READ", err);
            return true;
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"addr\":" + json_str(hex_u64(addr)) +
                            ",\"hex\":" + json_str(hex_encode(buf.data(), len)) + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/mem/write") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        std::vector<uint8_t> bytes;
        if (!hex_decode(jbody.str("hex", ""), bytes) || bytes.empty()) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "Valid non-empty hex string required");
            return true;
        }
        std::string ec, eh;
        if (!MemEngine::instance().write_mem(pid, addr, bytes.data(), bytes.size(), ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"addr\":" + json_str(hex_u64(addr)) +
                            ",\"written\":" + std::to_string(bytes.size()) + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/mem/batch") {
        pid_t pid = resolve_pid_arg(jbody, req);
        const JsonVal* ops = jbody.get("ops");
        if (!ops || ops->type != JsonVal::Array) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "ops array required");
            return true;
        }
        std::string arr = "[";
        for (size_t i = 0; i < ops->aval.size(); ++i) {
            if (i) arr += ",";
            const auto& op = ops->aval[i];
            std::string kind = op.str("op", "read");
            uint64_t addr = MemEngine::instance().resolve_addr(pid, op.u64("addr", 0), op.boolean("is_rva", false));
            if (kind == "read") {
                size_t len = static_cast<size_t>(std::min<uint64_t>(op.u64("len", 8), 65536));
                std::vector<uint8_t> buf(len);
                std::string err;
                bool ok = MemEngine::instance().read_mem(pid, addr, buf.data(), len, err);
                arr += "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"addr\":" + json_str(hex_u64(addr)) +
                       ",\"hex\":" + json_str(ok ? hex_encode(buf.data(), len) : "") + "}";
            } else {
                std::vector<uint8_t> bytes;
                std::string ec = "E_INVALID_ARG", eh;
                bool ok = kind == "write" && hex_decode(op.str("hex", ""), bytes) && !bytes.empty() && MemEngine::instance().write_mem(pid, addr, bytes.data(), bytes.size(), ec, eh);
                arr += "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"code\":" + json_str(ok ? "E_OK" : ec) + "}";
            }
        }
        arr += "]";
        resp.body = ok_resp("{\"results\":" + arr + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/mem/read_struct") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t base = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        const JsonVal* fields = jbody.get("fields");
        if (!fields || fields->type != JsonVal::Array) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "fields array required");
            return true;
        }
        std::string obj = "{";
        size_t failed = 0;
        for (size_t i = 0; i < fields->aval.size(); ++i) {
            if (i) obj += ",";
            const auto& f = fields->aval[i];
            std::string name = f.str("name", "f" + std::to_string(i));
            std::string type = f.str("type", "u32");
            uint64_t off = f.u64("offset", 0);
            uint8_t buf[64]{};
            size_t len = (type == "u8" || type == "i8") ? 1 : (type == "u16" || type == "i16") ? 2 :
                         (type == "u32" || type == "i32" || type == "f32") ? 4 :
                         (type == "cstr") ? static_cast<size_t>(std::min<uint64_t>(f.u64("len", 32), 63)) : 8;
            std::string err;
            const bool got = MemEngine::instance().read_mem(pid, base + off, buf, len, err);
            obj += json_str(name) + ":";
            if (!got) { obj += "null"; ++failed; }          // zeros would look like values
            else if (type == "f32") { float v; memcpy(&v, buf, 4); obj += json_float(v); }
            else if (type == "f64") { double v; memcpy(&v, buf, 8); obj += json_float(v, 15); }
            else if (type == "ptr" || type == "u64") { uint64_t v; memcpy(&v, buf, 8); obj += json_str(hex_u64(v)); }
            else if (type == "i32") { int32_t v; memcpy(&v, buf, 4); obj += std::to_string(v); }
            else if (type == "u32") { uint32_t v; memcpy(&v, buf, 4); obj += std::to_string(v); }
            else if (type == "cstr") { buf[len] = '\0'; obj += json_str(reinterpret_cast<const char*>(buf)); }
            else { obj += json_str(hex_encode(buf, len)); }
        }
        obj += "}";
        resp.body = ok_resp("{\"base\":" + json_str(hex_u64(base)) + ",\"fields\":" + obj + ",\"unreadable\":" + std::to_string(failed) + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/mem/window") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        size_t len = static_cast<size_t>(std::min<uint64_t>(jbody.u64("len", 256), 4096));
        std::vector<uint8_t> buf(len);
        std::string err;
        if (!MemEngine::instance().read_mem(pid, addr, buf.data(), len, err)) {
            resp.body = err_resp("E_MEM_READ", err);
            return true;
        }
        std::string lines;
        for (size_t i = 0; i < len; i += 16) {
            char hdr[32];
            snprintf(hdr, sizeof(hdr), "%016llx: ", static_cast<unsigned long long>(addr + i));
            lines += hdr;
            size_t n = std::min<size_t>(16, len - i);
            lines += hex_encode(buf.data() + i, n) + "  ";
            for (size_t j = 0; j < n; ++j) {
                char c = static_cast<char>(buf[i + j]);
                lines.push_back((c >= 32 && c < 127) ? c : '.');
            }
            lines.push_back('\n');
        }
        resp.body = ok_resp("{\"addr\":" + json_str(hex_u64(addr)) + ",\"dump\":" + json_str(lines) + "}");
        return true;
    }

    if (req.path == "/mem/freeze") {
        if (req.method == "GET") {
            auto list = MemEngine::instance().list_freezes();
            std::string arr = "[";
            for (size_t i = 0; i < list.size(); ++i) {
                if (i) arr += ",";
                arr += "{\"id\":" + std::to_string(list[i].id) + ",\"pid\":" + std::to_string(list[i].pid) +
                       ",\"addr\":" + json_str(hex_u64(list[i].addr)) +
                       ",\"hex\":" + json_str(hex_encode(list[i].bytes.data(), list[i].bytes.size())) + "}";
            }
            arr += "]";
            resp.body = ok_resp("{\"freezes\":" + arr + "}");
            return true;
        }
        if (req.method == "POST") {
            pid_t pid = resolve_pid_arg(jbody, req);
            uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
            std::vector<uint8_t> bytes;
            if (!hex_decode(jbody.str("hex", ""), bytes) || bytes.empty()) {
                resp.status = 400;
                resp.body = err_resp("E_INVALID_ARG", "Valid non-empty hex string required");
                return true;
            }
            std::string ec, eh;
            uint64_t id = MemEngine::instance().add_freeze(pid, addr, bytes, ec, eh);
            if (!id) {
                resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
                resp.body = err_resp(ec, eh);
                return true;
            }
            resp.body = ok_resp("{\"id\":" + std::to_string(id) + "}");
            return true;
        }
        if (req.method == "DELETE") {
            uint64_t id = req.params.count("id") ? strtoull(req.params.at("id").c_str(), nullptr, 10) : jbody.u64("id", 0);
            bool ok = MemEngine::instance().remove_freeze(id);
            resp.body = ok ? ok_resp("{\"removed\":" + std::to_string(id) + "}") : err_resp("E_NOT_FOUND", "Freeze ID not found");
            return true;
        }
    }
    if (req.method == "POST" && req.path == "/mem/freeze/clear") {
        MemEngine::instance().clear_freezes(-1);
        resp.body = ok_resp("{\"cleared\":true}");
        return true;
    }

    if (req.method == "GET" && req.path == "/mem/dump_eboot") {
        pid_t pid = resolve_pid_arg(jbody, req);
        const uint64_t kMaxRest = 128ULL * 1024 * 1024;
        uint64_t base = 0, size = 0;
        std::string err, img;
        bool ok = MemEngine::instance().dump_eboot(pid, base, size, nullptr, err);
        if (ok && size > kMaxRest) {
            resp.status = 413;
            resp.body = err_resp("E_TOO_LARGE", "Image is " + std::to_string(size) +
                                 " bytes: use DUMP_EBOOT on the binary stream (:9501)");
            return true;
        }
        if (ok) {
            ok = MemEngine::instance().dump_eboot(pid, base, size, [&img](const uint8_t* d, size_t n) {
                img.append(reinterpret_cast<const char*>(d), n);
                return true;
            }, err);
        }
        if (!ok) {
            resp.status = 500;
            resp.body = err_resp("E_DUMP_FAILED", err);
            return true;
        }
        resp.content_type = "application/octet-stream";
        resp.body = std::move(img);
        return true;
    }
    return false;
}

} // namespace ps5mod
