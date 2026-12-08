#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace vitabru::armv7 {

enum class MemoryAccess : std::uint8_t { Read, Write, Execute };

class MemoryFault final : public std::runtime_error {
public:
    MemoryFault(std::uint32_t address, MemoryAccess access, const std::string& message);
    [[nodiscard]] std::uint32_t address() const noexcept { return address_; }
    [[nodiscard]] MemoryAccess access() const noexcept { return access_; }
private:
    std::uint32_t address_;
    MemoryAccess access_;
};

class GuestMemory {
public:
    virtual ~GuestMemory() = default;
    [[nodiscard]] virtual std::uint8_t read8(std::uint32_t address) const = 0;
    virtual void write8(std::uint32_t address, std::uint8_t value) = 0;
    [[nodiscard]] virtual std::uint8_t fetch8(std::uint32_t address) const = 0;

    [[nodiscard]] std::uint16_t read16(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t read32(std::uint32_t address) const;
    [[nodiscard]] std::uint16_t fetch16(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t fetch32(std::uint32_t address) const;
    void write16(std::uint32_t address, std::uint16_t value);
    void write32(std::uint32_t address, std::uint32_t value);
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
