#pragma once
// Code and data image of the VFS redirect detour that is placed in a private cave of the game and entered from the
// start of libkernel `open` (see host/ps5mod/vfs_hook.py for the long description; this is the same builder, and
// tests/cpp/test_vfs_hook.cpp compares its output with bytes checked by a disassembler).
//
// At entry rdi = path. For each redirect, in order: compare the path with the source string; on equality count the hit,
// point rdi at the replacement string and stop. Then restore the scratch registers and jump to the daemon trampoline
// (stored in the slot after the hook is installed). Registers rax, rsi, rdx, r8, r9 are never touched (open is variadic:
// al carries the vector register count). The detour reads only its own cave: reading libkernel's execute-only text kills
// the game (SYSTEM_XO_VIOLATION).
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ps5mod {
namespace vfshook {

constexpr size_t kSlotOff = 0x400;
constexpr size_t kCountOff = 0x408;
constexpr size_t kWaitOff = 0x410;   // pause; jmp [slot]: see arm_wait()
constexpr size_t kEntryBase = 0x800;
constexpr size_t kEntryStride = 0x200;
constexpr size_t kDstDelta = 0x100;
constexpr size_t kMaxEntries = 8;
constexpr size_t kMaxPath = 255;
constexpr size_t kCaveSize = kEntryBase + kMaxEntries * kEntryStride;  // 6 KB, fits the daemon's 16 KB private page

struct Entry {
    std::string from;  // path as the game passes it to open(), e.g. /app0/Media/x
    std::string to;    // replacement path, absolute
};

inline bool plain_ascii_path(const std::string& p) {
    if (p.empty() || p.size() > kMaxPath || p[0] != '/') return false;
    for (unsigned char c : p) if (c < 0x20 || c > 0x7e) return false;
    return true;
}

inline bool validate(const std::vector<Entry>& e, std::string& err) {
    if (e.empty() || e.size() > kMaxEntries) { err = "1.." + std::to_string(kMaxEntries) + " redirects are supported"; return false; }
    for (const auto& x : e) {
        if (!plain_ascii_path(x.from) || !plain_ascii_path(x.to)) {
            err = "redirect paths must be absolute printable ASCII, at most 255 characters: " + x.from + " -> " + x.to;
            return false;
        }
    }
    return true;
}

namespace detail {
inline void put_rel32(std::vector<uint8_t>& c, size_t code_end_after_field, size_t target) {
    int32_t rel = static_cast<int32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(code_end_after_field));
    uint8_t b[4];
    memcpy(b, &rel, 4);
    c.insert(c.end(), b, b + 4);
}
}  // namespace detail

// Returns kCaveSize bytes, or an empty vector when the entries are invalid.
inline std::vector<uint8_t> build_cave(const std::vector<Entry>& entries) {
    std::string err;
    if (!validate(entries, err)) return {};
    std::vector<uint8_t> c;
    auto emit = [&c](std::initializer_list<int> b) { for (int x : b) c.push_back(static_cast<uint8_t>(x)); };
    emit({0x51});              // push rcx
    emit({0x41, 0x52});        // push r10
    emit({0x41, 0x53});        // push r11
    std::vector<size_t> done_jumps;
    for (size_t i = 0; i < entries.size(); ++i) {
        const size_t src_off = kEntryBase + i * kEntryStride;
        emit({0x49, 0x89, 0xFA});        // mov r10, rdi
        emit({0x4C, 0x8D, 0x1D});        // lea r11, [rip+SRC_i]
        detail::put_rel32(c, c.size() + 4, src_off);
        const size_t loop = c.size();
        emit({0x41, 0x8A, 0x0A});        // loop: mov cl, [r10]
        emit({0x41, 0x3A, 0x0B});        // cmp cl, [r11]
        emit({0x75, 0x00});              // jne next
        const size_t jne_at = c.size() - 1;
        emit({0x84, 0xC9});              // test cl, cl
        emit({0x74, 0x00});              // jz match
        const size_t jz_at = c.size() - 1;
        emit({0x49, 0xFF, 0xC2});        // inc r10
        emit({0x49, 0xFF, 0xC3});        // inc r11
        emit({0xEB, static_cast<int>((static_cast<int>(loop) - static_cast<int>(c.size() + 2)) & 0xFF)});  // jmp loop
        const size_t match = c.size();
        emit({0xF0, 0x48, 0xFF, 0x05});  // match: lock inc qword [rip+COUNT]
        detail::put_rel32(c, c.size() + 4, kCountOff);
        emit({0x48, 0x8D, 0x3D});        // lea rdi, [rip+DST_i]
        detail::put_rel32(c, c.size() + 4, src_off + kDstDelta);
        emit({0xE9, 0, 0, 0, 0});        // jmp done (patched below)
        done_jumps.push_back(c.size());
        const size_t next = c.size();
        c[jne_at] = static_cast<uint8_t>(next - (jne_at + 1));
        c[jz_at] = static_cast<uint8_t>(match - (jz_at + 1));
    }
    const size_t done = c.size();
    for (size_t end : done_jumps) {
        int32_t rel = static_cast<int32_t>(static_cast<int64_t>(done) - static_cast<int64_t>(end));
        memcpy(&c[end - 4], &rel, 4);
    }
    emit({0x41, 0x5B});        // done: pop r11
    emit({0x41, 0x5A});        // pop r10
    emit({0x59});              // pop rcx
    emit({0xFF, 0x25});        // jmp qword [rip+SLOT]
    detail::put_rel32(c, c.size() + 4, kSlotOff);
    if (c.size() > kSlotOff) return {};
    std::vector<uint8_t> img(kCaveSize, 0);
    memcpy(img.data(), c.data(), c.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const size_t off = kEntryBase + i * kEntryStride;
        memcpy(&img[off], entries[i].from.data(), entries[i].from.size());
        memcpy(&img[off + kDstDelta], entries[i].to.data(), entries[i].to.size());
    }
    return img;
}

// Until the slot holds the trampoline, `open` may already run through the hook. The slot first points at two instructions
// that jump through the slot again: the thread waits there for a moment instead of jumping to address 0.
inline void arm_wait(std::vector<uint8_t>& img, uint64_t cave) {
    const uint8_t code[4] = {0xF3, 0x90, 0xFF, 0x25};       // pause; jmp qword [rip+SLOT]
    memcpy(&img[kWaitOff], code, 4);
    const int32_t rel = static_cast<int32_t>(static_cast<int64_t>(kSlotOff) - static_cast<int64_t>(kWaitOff + 8));
    memcpy(&img[kWaitOff + 4], &rel, 4);
    const uint64_t self = cave + kWaitOff;
    memcpy(&img[kSlotOff], &self, 8);
}

}  // namespace vfshook
}  // namespace ps5mod
