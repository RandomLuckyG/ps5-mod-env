#pragma once

// REST handler groups. NetServer::dispatch() does the common work (Host/Origin checks, PIN, JSON body) and then
// asks each group in turn; the first one that recognises the route answers. Routes: tests/routes.manifest.

#include "net_server.hpp"
#include "common.hpp"
#include "mem_engine.hpp"

namespace ps5mod {

bool handle_ai(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // AI CONTROL PLANE
bool handle_fs(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // FILESYSTEM (/fs)
bool handle_logs(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // LOG HUB
bool handle_proc(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // PROCESS & VM_MAP
bool handle_mem(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // MEMORY R/W / BATCH / STRUCT / WINDOW / FREEZE / DUMP
bool handle_scan(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // SCANNER
bool handle_hooks(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // INLINE HOOK MANAGER
bool handle_debug(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // DEBUGGER CONTROLS (PAUSE / RESUME / REGS / STEP)
bool handle_watch(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // WATCHPOINTS
bool handle_exec(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // PRIVATE TRAMPOLINE CAVE & REMOTE CALL
bool handle_sprx(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // SPRX INJECTOR
bool handle_patch(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // PATCH ENGINE
bool handle_vfs_save(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // VFS & SAVE
bool handle_console(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // CONSOLE IO / PAD / CAPTURE / PERF / OVERLAY
bool handle_observe(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // STATUS AND WAITING (/console/status, /watch)
bool handle_macro(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // PAD MACROS
bool handle_mods(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // MOD PACKAGES
void mods_recover_at_start();  // repairs an install/rollback that a crash interrupted
bool handle_selftest(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);  // SELF-TEST

// Shared helpers used by several groups (defined in handlers/util.cpp)
std::string proc_to_json(const ProcInfo& p);
pid_t resolve_pid_arg(const JsonVal& body, const HttpRequest& req);
std::string build_snapshot_data(bool include_capture, uint64_t since_id, uint64_t prev_frame_hash);
std::string game_status_json();                  // GET /console/status
bool client_gone(const HttpRequest& req);        // the client closed the connection while its request waits
std::string header_value(const HttpRequest& req, const char* name);

} // namespace ps5mod
