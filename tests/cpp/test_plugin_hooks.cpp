#include <cstdio>
#include <cstdlib>

#include "../../src/plugin_hooks.hpp"

using namespace ps5mod::plughook;

#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

int main() {
    int32_t pid = 0; uint32_t seq = 0;
    CHECK(parse_request_name("321-7.req", pid, seq) && pid == 321 && seq == 7);
    CHECK(parse_request_name("5-0.req", pid, seq) && pid == 5 && seq == 0);
    CHECK(!parse_request_name("321-7.res", pid, seq));
    CHECK(!parse_request_name("321-7.req.tmp", pid, seq));
    CHECK(!parse_request_name("0-7.req", pid, seq));                  // pid 0
    CHECK(!parse_request_name("0321-7.req", pid, seq));               // leading zero
    CHECK(!parse_request_name("321--7.req", pid, seq));
    CHECK(!parse_request_name("-7.req", pid, seq) && !parse_request_name("321-.req", pid, seq));
    CHECK(!parse_request_name("../321-7.req", pid, seq));             // no path tricks
    CHECK(!parse_request_name("99999999999-1.req", pid, seq));        // overflow
    CHECK(!parse_request_name("4294967296-1.req", pid, seq));         // pid beyond int32
    CHECK(!parse_request_name("321-4294967296.req", pid, seq));       // seq beyond uint32
    CHECK(result_name(321, 7) == "321-7.res");

    Request r; std::string err;
    CHECK(parse_request("ret_int 0000000000001234 ffffffffffffffff\n", r, err) && r.op == Request::RetInt && r.rva == 0x1234 && r.value == -1);
    CHECK(parse_request("ret_int 0000000000001234 0000000000000007\n", r, err) && r.value == 7);
    CHECK(!parse_request("ret_int 0000000000001234 0000000000000007", r, err) && err == "incomplete");   // no newline yet
    CHECK(!parse_request("ret_int 0000000000000000 0000000000000007\n", r, err) && err == "invalid");   // rva 0
    CHECK(!parse_request("ret_int 0000000040000000 0000000000000007\n", r, err) && err == "invalid");   // rva too large
    CHECK(!parse_request("ret_int 1234 7\n", r, err));                                                  // not 16 digits
    CHECK(!parse_request("ret_int 000000000000123G 0000000000000007\n", r, err));
    CHECK(!parse_request("ret_int 0000000000001234 0000000000000007 x\n", r, err));
    CHECK(!parse_request("ret_int 0000000000001234 0000000000000007\nremove 1\n", r, err));              // two lines
    CHECK(!parse_request("detour 0000000000001234 0000000000000007\n", r, err));                        // modes other than ret_int are not offered
    CHECK(parse_request("remove 42\n", r, err) && r.op == Request::Remove && r.id == 42);
    CHECK(!parse_request("remove 0\n", r, err) && !parse_request("remove -1\n", r, err) && !parse_request("remove 12345678901\n", r, err));
    CHECK(!parse_request(std::string(200, 'a') + "\n", r, err));
    CHECK(answer_ok(9) == "OK 9\n" && answer_err("disabled") == "ERR disabled\n");

    Owners o;
    for (size_t i = 0; i < kMaxHooksPerPlugin; ++i) { CHECK(o.can_add(10)); o.add(10, 100 + i); }
    CHECK(!o.can_add(10) && o.can_add(11));                            // the limit is per plugin process
    CHECK(o.owns(10, 100) && !o.owns(11, 100));                        // a plugin cannot touch another one's hooks
    o.forget(10, 100);
    CHECK(!o.owns(10, 100) && o.can_add(10));
    auto all = o.take_all(10);
    CHECK(all.size() == kMaxHooksPerPlugin - 1 && o.count(10) == 0 && o.pids().empty());
    std::printf("plugin_hooks OK\n");
    return 0;
}
