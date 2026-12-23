#pragma once

#include <cassert>
#include <concepts>
#include <cstddef>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>

namespace Amaranth::Stl
{
    template<typename T>
    concept Integer = std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool>;

    // Integers and enums are both valid sources.
    template<typename T>
    concept Source = Integer<T> || std::is_enum_v<T>;

    namespace Detail
    {
        template<Source T>
        [[nodiscard]] constexpr auto Raw(T value) noexcept
        {
            if constexpr (std::is_enum_v<T>)
                return static_cast<std::underlying_type_t<T>>(value);
            else
                return value;
        }

        // std::in_range / std::cmp_* reject char types, so map them to plain integers.
        template<Integer T>
        using Standard = std::conditional_t<std::is_signed_v<T>, std::make_signed_t<T>, std::make_unsigned_t<T>>;

        template<Integer To, Integer From>
        [[nodiscard]] constexpr bool Fits(From value) noexcept
        {
            return std::in_range<Standard<To>>(static_cast<Standard<From>>(value));
        }
    } // namespace Detail

    // Keeps the low bits and discards the rest. Well-defined since C++20.
    //   u64 -> u32 : low 32 bits
    //   u64 -> s16 : low 16 bits, read as two's complement
    template<Integer To, Source From>
    [[nodiscard]] constexpr To Truncate(From value) noexcept
    {
        return static_cast<To>(Detail::Raw(value));
    }

    // For values that must fit: asserts in debug, truncates in release.
    template<Integer To, Source From>
    [[nodiscard]] constexpr To Checked(From value) noexcept
    {
        assert(Detail::Fits<To>(Detail::Raw(value)) && "SF::Cast::Checked: value out of range");
        return Truncate<To>(value);
    }

    template<Integer To, Source From>
    [[nodiscard]] constexpr std::optional<To> Try(From value) noexcept
    {
        if (!Detail::Fits<To>(Detail::Raw(value)))
            return std::nullopt;
        return Truncate<To>(value);
    }

    // Clamps to the destination's range.
    template<Integer To, Source From>
    [[nodiscard]] constexpr To Saturate(From value) noexcept
    {
        const auto raw = Detail::Raw(value);
        if (Detail::Fits<To>(raw))
            return static_cast<To>(raw);

        if constexpr (std::is_signed_v<decltype(raw)>)
        {
            if (raw < 0)
                return std::numeric_limits<To>::min();
        }
        return std::numeric_limits<To>::max();
    }

    // Same width, change of signedness only.
    template<Integer From>
    [[nodiscard]] constexpr auto ToSigned(From value) noexcept
    {
        return static_cast<std::make_signed_t<From>>(value);
    }

    template<Integer From>
    [[nodiscard]] constexpr auto ToUnsigned(From value) noexcept
    {
        return static_cast<std::make_unsigned_t<From>>(value);
    }

    // Iterator offsets: it + Diff(index)
    template<Source From>
    [[nodiscard]] constexpr std::ptrdiff_t Diff(From value) noexcept
    {
        return Checked<std::ptrdiff_t>(value);
    }

    // Deduces the destination type from context. Truncates.
    template<Source From>
    class [[nodiscard]] AutoCastImpl
    {
    public:
        constexpr explicit AutoCastImpl(From value) noexcept : m_value(value) {}

        // rvalue only, so a stored `auto x = Auto(v);` cannot convert later by accident.
        template<Integer To>
        constexpr operator To() const && noexcept
        {
            return Truncate<To>(m_value);
        }

    private:
        From m_value;
    };

    template<Source From>
    [[nodiscard]] constexpr AutoCastImpl<From> AutomaticCast(From value) noexcept
    {
        return AutoCastImpl<From>{value};
    }
} // namespace Amaranth::Stl
