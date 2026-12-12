#include "runtime/CodeDetour.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>
#include <string>

REX_W32_IMPORT(void*, RtlLookupFunctionEntry, std::uint64_t, std::uint64_t*, void*);

namespace CodeDetour
{
    namespace
    {
        // The x64 RUNTIME_FUNCTION and UNWIND_INFO layouts. A chunk whose unwind
        // info has UNW_FLAG_CHAININFO continues the function of the RUNTIME_FUNCTION
        // stored after its unwind codes, whose count is rounded up to even.
        struct RuntimeFunction
        {
            std::uint32_t begin;
            std::uint32_t end;
            std::uint32_t unwindInfo;
        };

        constexpr std::uint8_t kUnwindChainInfo = 0x4;

        const RuntimeFunction* LookupFunctionEntry(std::uintptr_t a_address, std::uintptr_t& a_imageBase)
        {
            std::uint64_t imageBase = 0;
            const auto* entry = static_cast<const RuntimeFunction*>(
                ::W32_IMPL_RtlLookupFunctionEntry(static_cast<std::uint64_t>(a_address), &imageBase, nullptr));
            a_imageBase = static_cast<std::uintptr_t>(imageBase);
            return entry;
        }

        const RuntimeFunction* FindRootEntry(const RuntimeFunction* a_entry, std::uintptr_t a_imageBase)
        {
            while (true)
            {
                const auto* unwind = reinterpret_cast<const std::uint8_t*>(a_imageBase + a_entry->unwindInfo);
                if (((unwind[0] >> 3) & kUnwindChainInfo) == 0)
                {
                    return a_entry;
                }
                const std::size_t codes = (unwind[2] + 1u) & ~1u;
                a_entry = reinterpret_cast<const RuntimeFunction*>(unwind + 4 + codes * sizeof(std::uint16_t));
            }
        }

        // The end of the code contiguous with a_address that belongs to its
        // function: its own chunk and the chunks right after it that chain to the
        // same function, as the compiler emits a function split around a call. 0
        // when the address has no function entry.
        std::uintptr_t FindFunctionEnd(std::uintptr_t a_address)
        {
            std::uintptr_t imageBase = 0;
            const auto* entry = LookupFunctionEntry(a_address, imageBase);
            if (!entry)
            {
                return 0;
            }
            const auto rootBegin = FindRootEntry(entry, imageBase)->begin;
            auto end = imageBase + entry->end;
            while (const auto* next = LookupFunctionEntry(end, imageBase))
            {
                if (next->begin != end - imageBase || FindRootEntry(next, imageBase)->begin != rootBegin)
                {
                    break;
                }
                end = imageBase + next->end;
            }
            return end;
        }

        // windows.h macros shadow the REX constants of these names.
        constexpr std::uint32_t kMemCommit = 0x1000;
        constexpr std::uint32_t kPageNoAccess = 0x01;
        constexpr std::uint32_t kPageGuard = 0x100;
        constexpr std::size_t kLoggedByteCount = 16;
        constexpr std::size_t kLoggedForeignCallCount = 8;
        // Another plugin's detour usually reaches its thunk through one trampoline
        // jump; a few more cover chained detours.
        constexpr int kFollowedJumpCount = 4;

        bool IsReadable(std::uintptr_t a_address, std::size_t a_size)
        {
            REX::W32::MEMORY_BASIC_INFORMATION info{};
            if (REX::W32::VirtualQuery(reinterpret_cast<const void*>(a_address), &info, sizeof(info)) == 0)
            {
                return false;
            }
            const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.baseAddress) + info.regionSize;
            return info.state == kMemCommit && (info.protect & (kPageNoAccess | kPageGuard)) == 0
                && a_address + a_size <= regionEnd;
        }

        // The module's base for an address inside a loaded image.
        std::uintptr_t GetAllocationBase(std::uintptr_t a_address)
        {
            REX::W32::MEMORY_BASIC_INFORMATION info{};
            if (REX::W32::VirtualQuery(reinterpret_cast<const void*>(a_address), &info, sizeof(info)) == 0)
            {
                return 0;
            }
            return reinterpret_cast<std::uintptr_t>(info.allocationBase);
        }

        bool IsGameCode(std::uintptr_t a_address)
        {
            return GetAllocationBase(a_address) == REL::Module::get().base();
        }

        std::uintptr_t ReadJumpTarget(std::uintptr_t a_address)
        {
            if (!IsReadable(a_address, 6))
            {
                return 0;
            }
            const auto* code = reinterpret_cast<const std::uint8_t*>(a_address);
            std::int32_t displacement = 0;
            if (code[0] == 0xE9)
            {
                std::memcpy(&displacement, code + 1, sizeof(displacement));
                return a_address + kBranchSize + displacement;
            }
            if (code[0] == 0xFF && code[1] == 0x25)
            {
                std::memcpy(&displacement, code + 2, sizeof(displacement));
                const auto slot = a_address + 6 + displacement;
                std::uintptr_t destination = 0;
                if (IsReadable(slot, sizeof(destination)))
                {
                    std::memcpy(&destination, reinterpret_cast<const void*>(slot), sizeof(destination));
                }
                return destination;
            }
            return 0;
        }

        std::string FormatBytes(std::uintptr_t a_address)
        {
            if (!IsReadable(a_address, kLoggedByteCount))
            {
                return "unreadable";
            }
            std::string text;
            for (std::size_t i = 0; i < kLoggedByteCount; ++i)
            {
                text += std::format("{:02X}", reinterpret_cast<const std::uint8_t*>(a_address)[i]);
            }
            return text;
        }

        std::string DescribeDestination(std::uintptr_t a_address)
        {
            for (int jump = 0; jump < kFollowedJumpCount; ++jump)
            {
                const auto next = ReadJumpTarget(a_address);
                if (next == 0)
                {
                    break;
                }
                a_address = next;
            }
            const auto base = GetAllocationBase(a_address);
            std::wstring path(1024, L'\0');
            const auto length = base == 0 ? 0
                                          : REX::W32::GetModuleFileNameW(reinterpret_cast<REX::W32::HMODULE>(base),
                                                path.data(), static_cast<std::uint32_t>(path.size()));
            if (length == 0 || length >= path.size())
            {
                return std::format("{:#x} outside any module", a_address);
            }
            path.resize(length);
            const auto name = SKSE::stl::utf16_to_utf8(std::filesystem::path{ path }.filename().wstring());
            return std::format("{}+{:#x}", name.value_or("?"), a_address - base);
        }

        std::uintptr_t FindSetupCall(
            std::uintptr_t a_begin, std::uintptr_t a_end, std::span<const std::uint8_t> a_setup)
        {
            std::uintptr_t found = 0;
            for (auto site = a_begin + a_setup.size(); site + kBranchSize <= a_end; ++site)
            {
                if (*reinterpret_cast<const std::uint8_t*>(site) == 0xE8
                    && std::memcmp(reinterpret_cast<const void*>(site - a_setup.size()), a_setup.data(), a_setup.size())
                        == 0)
                {
                    if (found != 0)
                    {
                        return 0;
                    }
                    found = site;
                }
            }
            return found;
        }

        void LogForeignCalls(std::uintptr_t a_begin, std::uintptr_t a_end, REL::ID a_caller)
        {
            std::size_t logged = 0;
            for (auto site = a_begin; site + kBranchSize <= a_end && logged < kLoggedForeignCallCount; ++site)
            {
                // A byte scan also decodes calls inside other instructions; a
                // detour's call leads to a trampoline jump.
                const auto target = ReadCallTarget(site);
                if (target != 0 && !IsGameCode(target) && ReadJumpTarget(target) != 0)
                {
                    logs::error("  call at ID {} + {:#x} leads to {}", a_caller.id(), site - a_begin,
                        DescribeDestination(target));
                    ++logged;
                }
            }
        }
    }

    std::uintptr_t WriteEntryDetour(REL::ID a_id, std::span<const std::uint8_t> a_prologue, std::uintptr_t a_thunk,
        std::string_view a_name, std::ptrdiff_t a_offset)
    {
        const auto target = REL::Relocation<std::uintptr_t>{ a_id }.address() + a_offset;
        if (a_prologue.size() < kBranchSize)
        {
            logs::error("Did not install {} hook: prologue shorter than a branch", a_name);
            return 0;
        }
        if (std::memcmp(reinterpret_cast<const void*>(target), a_prologue.data(), a_prologue.size()) != 0)
        {
            // Calling the branch's destination is what the entry does now. Only
            // the first kBranchSize bytes are replaced, so the rest of a longer
            // absolute jump stays behind unreached.
            if (const auto destination = ReadJumpTarget(target); destination != 0)
            {
                logs::info("Chained {} hook at ID {} + {:#x} to another plugin's detour: {}", a_name, a_id.id(),
                    a_offset, DescribeDestination(destination));
                (void)SKSE::GetTrampoline().write_branch<5>(target, a_thunk);
                return destination;
            }
            logs::error("Did not install {} hook: unexpected entry bytes at ID {} + {:#x}: {}", a_name, a_id.id(),
                a_offset, FormatBytes(target));
            return 0;
        }

        auto& trampoline = SKSE::GetTrampoline();
        auto* gateway = static_cast<std::uint8_t*>(trampoline.allocate(a_prologue.size() + kAbsoluteJumpSize));
        std::memcpy(gateway, a_prologue.data(), a_prologue.size());
        const std::array<std::uint8_t, 6> jump{ 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };
        const std::uintptr_t resume = target + a_prologue.size();
        std::memcpy(gateway + a_prologue.size(), jump.data(), jump.size());
        std::memcpy(gateway + a_prologue.size() + jump.size(), &resume, sizeof(resume));

        // Pad the rest of a longer prologue so the patched entry disassembles
        // cleanly; execution never reaches these bytes.
        for (auto offset = kBranchSize; offset < a_prologue.size(); ++offset)
        {
            REL::safe_write(target + offset, std::uint8_t{ 0x90 });
        }
        (void)trampoline.write_branch<5>(target, a_thunk);
        return reinterpret_cast<std::uintptr_t>(gateway);
    }

    std::uintptr_t WriteCallDetour(
        REL::ID a_id, std::ptrdiff_t a_offset, std::uintptr_t a_thunk, std::string_view a_name)
    {
        const auto site = REL::Relocation<std::uintptr_t>{ a_id }.address() + a_offset;
        if (*reinterpret_cast<const std::uint8_t*>(site) != 0xE8)
        {
            logs::error("Did not install {} hook: no call at ID {} + {:#x}: {}", a_name, a_id.id(), a_offset,
                FormatBytes(site));
            return 0;
        }
        return SKSE::GetTrampoline().write_call<5>(site, a_thunk);
    }

    std::uintptr_t WriteCalleeDetour(REL::ID a_caller, REL::ID a_callee, std::uintptr_t a_thunk,
        std::string_view a_name, std::span<const std::uint8_t> a_setup)
    {
        const auto caller = REL::Relocation<std::uintptr_t>{ a_caller }.address();
        const auto callee = REL::Relocation<std::uintptr_t>{ a_callee }.address();
        const auto end = FindFunctionEnd(caller);
        if (end == 0)
        {
            logs::error("Did not install {} hook: no function entry for ID {}", a_name, a_caller.id());
            return 0;
        }
        for (auto site = caller; site + kBranchSize <= end; ++site)
        {
            if (ReadCallTarget(site) == callee)
            {
                logs::debug("Found {} call at ID {} + {:#x}", a_name, a_caller.id(), site - caller);
                return SKSE::GetTrampoline().write_call<5>(site, a_thunk);
            }
        }
        if (!a_setup.empty())
        {
            const auto site = FindSetupCall(caller, end, a_setup);
            const auto target = site != 0 ? ReadCallTarget(site) : 0;
            if (target != 0 && !IsGameCode(target) && IsReadable(target, kBranchSize))
            {
                logs::info("Chained {} hook at ID {} + {:#x} to another plugin's call detour: {}", a_name,
                    a_caller.id(), site - caller, DescribeDestination(target));
                (void)SKSE::GetTrampoline().write_call<5>(site, a_thunk);
                return target;
            }
        }
        logs::error("Did not install {} hook: no call to ID {} in ID {}; calls out of the game there:", a_name,
            a_callee.id(), a_caller.id());
        LogForeignCalls(caller, end, a_caller);
        return 0;
    }

    bool WriteIndirectCallDetour(REL::ID a_id, std::ptrdiff_t a_offset, std::span<const std::uint8_t> a_expected,
        std::uintptr_t a_thunk, std::string_view a_name)
    {
        constexpr std::size_t kCallSize = 6;
        const auto site = REL::Relocation<std::uintptr_t>{ a_id }.address() + a_offset;
        if (a_expected.size() < kCallSize
            || std::memcmp(reinterpret_cast<const void*>(site), a_expected.data(), a_expected.size()) != 0)
        {
            logs::error("Did not install {} hook: unexpected call bytes at ID {} + {:#x}", a_name, a_id.id(), a_offset);
            return false;
        }
        auto* slot = static_cast<std::uintptr_t*>(SKSE::GetTrampoline().allocate(sizeof(std::uintptr_t)));
        const auto displacement
            = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(slot)) - static_cast<std::int64_t>(site + kCallSize);
        if (displacement < (std::numeric_limits<std::int32_t>::min)()
            || displacement > (std::numeric_limits<std::int32_t>::max)())
        {
            logs::error("Did not install {} hook: trampoline out of reach of ID {} + {:#x}", a_name, a_id.id(), a_offset);
            return false;
        }
        *slot = a_thunk;
        const auto disp32 = static_cast<std::int32_t>(displacement);
        std::array<std::uint8_t, kCallSize> call{ 0xFF, 0x15 };
        std::memcpy(call.data() + 2, &disp32, sizeof(disp32));
        for (auto offset = kCallSize; offset < a_expected.size(); ++offset)
        {
            REL::safe_write(site + offset, std::uint8_t{ 0x90 });
        }
        REL::safe_write(site, call.data(), call.size());
        return true;
    }

    std::uintptr_t ReadCallTarget(std::uintptr_t a_site)
    {
        if (*reinterpret_cast<const std::uint8_t*>(a_site) != 0xE8)
        {
            return 0;
        }
        std::int32_t displacement = 0;
        std::memcpy(&displacement, reinterpret_cast<const void*>(a_site + 1), sizeof(displacement));
        return a_site + kBranchSize + displacement;
    }
}
