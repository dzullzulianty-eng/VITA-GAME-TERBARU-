#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace vitabru::armv7 {

enum class MemoryAccess : std::uint8_t { Read, Write, Execute };
enum class MemoryPrivilege : std::uint8_t { User, Kernel };
enum class MemoryFaultReason : std::uint8_t {
    UnmappedAddress, PermissionDenied, UserAccessDenied,
    PhysicalAddressUnmapped, PhysicalPermissionDenied, AddressOverflow
};

class MemoryFault final : public std::runtime_error {
public:
    MemoryFault(std::uint32_t address, MemoryAccess access, const std::string& message);
    MemoryFault(std::uint32_t address, MemoryAccess access, MemoryFaultReason reason,
                const std::string& message, std::uint32_t physical_address = 0U,
                bool has_physical_address = false);
    [[nodiscard]] std::uint32_t address() const noexcept { return address_; }
    [[nodiscard]] MemoryAccess access() const noexcept { return access_; }
    [[nodiscard]] MemoryFaultReason reason() const noexcept { return reason_; }
    [[nodiscard]] bool has_physical_address() const noexcept { return has_physical_address_; }
    [[nodiscard]] std::uint32_t physical_address() const noexcept { return physical_address_; }
private:
    std::uint32_t address_;
    MemoryAccess access_;
    MemoryFaultReason reason_{MemoryFaultReason::UnmappedAddress};
    std::uint32_t physical_address_{0U};
    bool has_physical_address_{false};
};

class GuestMemory {
public:
    virtual ~GuestMemory() = default;
    [[nodiscard]] virtual std::uint8_t read8(std::uint32_t address) const = 0;
    virtual void write8(std::uint32_t address, std::uint8_t value) = 0;
    [[nodiscard]] virtual std::uint8_t fetch8(std::uint32_t address) const = 0;

    [[nodiscard]] virtual std::uint8_t read8(std::uint32_t address, MemoryPrivilege privilege) const;
    virtual void write8(std::uint32_t address, std::uint8_t value, MemoryPrivilege privilege);
    [[nodiscard]] virtual std::uint8_t fetch8(std::uint32_t address, MemoryPrivilege privilege) const;

    [[nodiscard]] std::uint16_t read16(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t read32(std::uint32_t address) const;
    [[nodiscard]] std::uint16_t fetch16(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t fetch32(std::uint32_t address) const;
    void write16(std::uint32_t address, std::uint16_t value);
    void write32(std::uint32_t address, std::uint32_t value);

    [[nodiscard]] virtual std::uint16_t read16(std::uint32_t address, MemoryPrivilege privilege) const;
    [[nodiscard]] virtual std::uint32_t read32(std::uint32_t address, MemoryPrivilege privilege) const;
    [[nodiscard]] virtual std::uint16_t fetch16(std::uint32_t address, MemoryPrivilege privilege) const;
    [[nodiscard]] virtual std::uint32_t fetch32(std::uint32_t address, MemoryPrivilege privilege) const;
    virtual void write16(std::uint32_t address, std::uint16_t value, MemoryPrivilege privilege);
    virtual void write32(std::uint32_t address, std::uint32_t value, MemoryPrivilege privilege);
};

class AddressSpace final : public GuestMemory {
public:
    enum Permission : std::uint8_t {
        Read = 1U << 0U, Write = 1U << 1U, Execute = 1U << 2U,
        ReadWrite = Read | Write, ReadExecute = Read | Execute,
        ReadWriteExecute = Read | Write | Execute,
    };

    AddressSpace() = default;
    void map(std::uint32_t base, std::size_t size, std::uint8_t permissions);
    void unmap(std::uint32_t base);
    void clear() noexcept;

    [[nodiscard]] std::uint8_t read8(std::uint32_t address) const override;
    void write8(std::uint32_t address, std::uint8_t value) override;
    [[nodiscard]] std::uint8_t fetch8(std::uint32_t address) const override;
    [[nodiscard]] std::size_t mapped_bytes() const noexcept;
    [[nodiscard]] bool is_mapped(std::uint32_t address, MemoryAccess access) const noexcept;

private:
    struct Region {
        std::uint32_t base{};
        std::size_t size{};
        std::uint8_t permissions{};
        std::vector<std::uint8_t> bytes{};
    };
    [[nodiscard]] const Region* find_region(std::uint32_t address, MemoryAccess access) const noexcept;
    [[nodiscard]] Region* find_region(std::uint32_t address, MemoryAccess access) noexcept;
    [[nodiscard]] static std::uint8_t permission_for(MemoryAccess access) noexcept;
    std::vector<Region> regions_{};
};

} // namespace vitabru::armv7
