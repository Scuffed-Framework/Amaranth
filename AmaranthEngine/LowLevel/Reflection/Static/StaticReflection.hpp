#pragma once
/*
Compile-time reflection, no external deps (C++20, MSVC / Clang / GCC).
    1. Type names            Amaranth::Reflection::TypeName<T>(), StaticTypeId<T>()
    2. Enum reflection       enum_count / enum_values / enum_names / enum_name /
                            enum_cast / enum_index / enum_contains / enum_for_each
    3. Flag enums            enum_flags_name / enum_flags_cast
    4. Member reflection     AMARANTH_FIELDS / AMARANTH_FIELD  +  for_each_field / visit_field

    enum class Blend : uint8_t { Opaque, Alpha, Additive };

    static_assert(Amaranth::Reflection::enum_count<Blend>() == 3);
    constexpr auto n = Amaranth::Reflection::enum_name(Blend::Alpha);      // "Alpha"      (value -> name)
    constexpr auto m = Amaranth::Reflection::enum_name<Blend::Alpha>();    // "Alpha"      (compile-time, any value)
    auto b = Amaranth::Reflection::enum_cast<Blend>("Additive");           // optional<Blend>
    auto c = Amaranth::Reflection::enum_cast<Blend>(1);                    // optional<Blend>, Alpha

Dense enums (fixed underlying type): values are discovered by probing a range (default -128..128, or 0..128
for unsigned underlying types). Widen/narrow it per enum BEFORE first use:

    AMARANTH_ENUM_RANGE(MyEnum, 0, 1024)

Plain enums ("enum Foo { A, B }", "typedef enum { A, B } Foo;") work too. Their valid value range is detected
automatically (up to 127), because probing outside an enum's own value range is not a constant expression.
For larger values, vouch for a range yourself: AMARANTH_ENUM_RANGE(Foo, 0, N).

Sparse enums (VkFormat, VkResult, VkStructureType...): list the enumerators, names come from the compiler.

    AMARANTH_ENUM_VALUES(VkFormat, VK_FORMAT_UNDEFINED, VK_FORMAT_R8G8B8A8_UNORM, ...)

Bit-flag enums: probes every bit instead of a numeric range. Must have a fixed underlying type.

    enum class Usage : uint32_t { None = 0, Vertex = 1, Index = 2, Uniform = 4 };
    AMARANTH_ENUM_FLAGS(Usage)
    enum_flags_name(Usage::Vertex | Usage::Uniform)   // "Vertex|Uniform"

    struct Cloud
    {
       AMARANTH_TYPE_INFO(Cloud)
       float    m_scale = 1.0f;
       uint32_t m_mips  = 4;
       AMARANTH_FIELDS(AMARANTH_FIELD(m_scale), AMARANTH_FIELD(m_mips))
    };

    Amaranth::Reflection::for_each_field(cloud, [](string_view name, auto& v) { ... });
    Amaranth::Reflection::visit_field(cloud, "m_mips", [](auto& v) { v = 8; });
*/
#include "../RTTI/TypeId.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace Amaranth::Reflection
{

    namespace Detail
    {
#if defined(_MSC_VER)
        inline constexpr std::string_view TypeKey = "TypeSig<";
        inline constexpr std::string_view EnumKey = "EnumSig<";
#else
        inline constexpr std::string_view TypeKey = "T = ";
        inline constexpr std::string_view EnumKey = "V = ";
#endif

        template<typename T>
        constexpr const char *TypeSig()
        {
            return AMARANTH_RTTI_FUNC_SIG;
        }

        template<auto V>
        constexpr const char *EnumSig()
        {
            return AMARANTH_RTTI_FUNC_SIG;
        }

        // Get the template argument text out of a compiler function signature
        constexpr std::string_view ExtractArg(const std::string_view sig, const std::string_view key)
        {
            const auto b = sig.find(key);
            if (b == std::string_view::npos)
                return {};
            const auto start = b + key.size();
#if defined(_MSC_VER)
            const auto e = sig.rfind(">(");
#else
            const auto e = sig.rfind(']');
#endif
            if (e == std::string_view::npos || e < start)
                return {};
            return sig.substr(start, e - start);
        }

        constexpr bool StartsWith(const std::string_view s, const std::string_view p)
        {
            return s.size() >= p.size() && s.substr(0, p.size()) == p;
        }

        constexpr std::string_view StripKeyword(const std::string_view s)
        {
            for (const std::string_view kw: {std::string_view("struct "), std::string_view("class "),
                                             std::string_view("enum "), std::string_view("union ")})
            {
                if (StartsWith(s, kw))
                    return s.substr(kw.size());
            }
            return s;
        }

        constexpr bool IsIdentStart(const char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        }

        constexpr std::string_view LastSegment(const std::string_view s)
        {
            const auto p = s.rfind("::");
            return p == std::string_view::npos ? s : s.substr(p + 2);
        }

        constexpr uint64_t Fnv1a(const std::string_view s)
        {
            uint64_t h = FnvOffset;
            for (const char c: s)
                h = (h ^ static_cast<uint64_t>(static_cast<unsigned char>(c))) *
                    ::Amaranth::Reflection::Detail::FnvPrime;
            return h;
        }
    } // namespace Detail

    // Fully qualified, compiler-spelled type name, e.g. "namespace::Foo<int>".
    template<typename T>
    constexpr std::string_view TypeName()
    {
        return Detail::StripKeyword(Detail::ExtractArg(Detail::TypeSig<T>(), Detail::TypeKey));
    }

    template<typename T>
    constexpr TypeId StaticTypeId()
    {
        return TypeId(Detail::Fnv1a(TypeName<std::decay_t<T>>()));
    }

    namespace Detail
    {
        // `enum class` and `enum Foo : int` accept `Foo{underlyingValue}`; a plain `enum Foo { A, B }` does not.
        template<typename E, bool = std::is_enum_v<E>>
        struct HasFixedUnderlyingType : std::false_type
        {
        };

        template<typename E>
                struct HasFixedUnderlyingType<E, true> : std::bool_constant < requires(std::underlying_type_t<E> u)
        {
            E{u};
        }>{};

#if defined(__clang__)
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wenum-constexpr-conversion"
#endif
        // True when static_cast<E>(V) is a valid constant expression. For enums without a fixed underlying type
        // this is false for values outside the enum's value range (soft failure, not a hard error).
        template<typename E, long long V>
        inline constexpr bool IsValidEnumValue = requires {
            typename std::integral_constant<std::underlying_type_t<E>,
                                            static_cast<std::underlying_type_t<E>>(static_cast<E>(V))>;
        };

        // Largest valid (2^k - 1), capped at 127. The value range of a plain enum is [0, 2^M-1]
        // (or [-2^M, 2^M-1] with negative enumerators).
        template<typename E, int K = 1>
        constexpr int ProbeHigh()
        {
            if constexpr (K > 7)
                return (1 << 7) - 1;
            else if constexpr (IsValidEnumValue<E, (1LL << K) - 1>)
                return ProbeHigh<E, K + 1>();
            else
                return (1 << (K - 1)) - 1;
        }
#if defined(__clang__)
    #pragma clang diagnostic pop
#endif

        template<typename E>
        constexpr int DefaultMax()
        {
            if constexpr (HasFixedUnderlyingType<E>::value)
                return 128;
            else
                return ProbeHigh<E>();
        }

        template<typename E>
        constexpr int DefaultMin()
        {
            if constexpr (HasFixedUnderlyingType<E>::value)
                return std::is_signed_v<std::underlying_type_t<E>> ? -128 : 0;
            else if constexpr (IsValidEnumValue<E, -1>) // has negative enumerators: range is [-2^M, 2^M-1]
                return -(ProbeHigh<E>() + 1);
            else
                return 0;
        }
    } // namespace Detail

    template<typename E>
    struct EnumRange
    {
        static constexpr int Min      = Detail::DefaultMin<E>();
        static constexpr int Max      = Detail::DefaultMax<E>(); // inclusive
        static constexpr bool IsFlags = false;
        static constexpr bool Explicit =
                false; // true when AMARANTH_ENUM_RANGE / AMARANTH_ENUM_FLAGS gave this enum its range
    };

    // Explicit enumerator list for sparse enums (VkFormat, ...). Specialise via AMARANTH_ENUM_VALUES.
    template<typename E>
    struct EnumList
    {
        static constexpr bool Present = false;
    };

    // Every enum is reflectable: fixed-type enums are probed over their range, plain enums get an
    // auto-detected range, sparse enums can supply an explicit list.
    template<typename E>
    inline constexpr bool IsEnumReflectable = std::is_enum_v<E>;

    namespace Detail
    {
        template<typename E>
        constexpr int CandidateCount()
        {
            using R = EnumRange<E>;
            if constexpr (R::IsFlags)
                return static_cast<int>(sizeof(std::underlying_type_t<E>) * 8) + 1; // zero + each bit
            else
            {
                static_assert(R::Max >= R::Min, "EnumRange: Max must be >= Min");
                return R::Max - R::Min + 1;
            }
        }

        template<typename E, int I>
        constexpr E Candidate()
        {
            using R = EnumRange<E>;
            using U = std::underlying_type_t<E>;
            if constexpr (R::IsFlags)
            {
                using UU = std::make_unsigned_t<U>;
                if constexpr (I == 0)
                    return static_cast<E>(static_cast<U>(0));
                else
                    return static_cast<E>(static_cast<U>(static_cast<UU>(UU{1} << (I - 1))));
            } else
            {
                return static_cast<E>(static_cast<U>(R::Min + I));
            }
        }

        // Empty result == "not a named enumerator".
        template<auto V>
        constexpr std::string_view EnumNameOf()
        {
            static_assert(std::is_enum_v<decltype(V)>, "EnumNameOf expects an enum value");
            if constexpr (constexpr std::string_view raw = Detail::ExtractArg(EnumSig<V>(), EnumKey);
                          raw.empty() || !IsIdentStart(raw[0]))
                return {}; // "(Color)5" / "(enum Color)0x5" style output for unnamed values
            else
                return LastSegment(raw);
        }

        template<typename E, int... I>
        constexpr std::array<std::string_view, sizeof...(I)> RawNames(std::integer_sequence<int, I...>)
        {
            return {{EnumNameOf<Candidate<E, I>()>()...}};
        }

        template<typename E, int... I>
        constexpr std::array<E, sizeof...(I)> RawValues(std::integer_sequence<int, I...>)
        {
            return {{Candidate<E, I>()...}};
        }

        // Names for an explicit AMARANTH_ENUM_VALUES list.
        template<typename E, size_t... I>
        constexpr std::array<std::string_view, sizeof...(I)> ListNames(std::index_sequence<I...>)
        {
            return {{EnumNameOf<EnumList<E>::Values[I]>()...}};
        }

        template<typename E>
        constexpr auto CollectNames()
        {
            if constexpr (EnumList<E>::Present)
                return ListNames<E>(std::make_index_sequence<EnumList<E>::Count>{});
            else
                return RawNames<E>(std::make_integer_sequence<int, CandidateCount<E>()>{});
        }

        template<typename E>
        constexpr auto CollectValues()
        {
            if constexpr (EnumList<E>::Present)
            {
                std::array<E, EnumList<E>::Count> out{};
                for (size_t i = 0; i < out.size(); ++i)
                    out[i] = EnumList<E>::Values[i];
                return out;
            } else
            {
                return RawValues<E>(std::make_integer_sequence<int, CandidateCount<E>()>{});
            }
        }

        template<size_t N>
        constexpr size_t CountNamed(const std::array<std::string_view, N> &names)
        {
            size_t n = 0;
            for (const auto &s: names)
                n += s.empty() ? 0 : 1;
            return n;
        }

        template<typename E, size_t Count>
        struct Compacted
        {
            std::array<E, Count> values{};
            std::array<std::string_view, Count> names{};
        };

        template<typename E, size_t Count, size_t N>
        constexpr Compacted<E, Count> Compact(const std::array<E, N> &vals,
                                              const std::array<std::string_view, N> &names)
        {
            Compacted<E, Count> out{};
            size_t k = 0;
            for (size_t i = 0; i < N; ++i)
            {
                if (!names[i].empty())
                {
                    out.values[k] = vals[i];
                    out.names[k]  = names[i];
                    ++k;
                }
            }
            return out;
        }

        template<typename E>
        struct EnumTable
        {
            static_assert(std::is_enum_v<E>, "enum reflection requires an enum type");

            static constexpr auto AllNames  = CollectNames<E>();
            static constexpr auto AllValues = CollectValues<E>();
            static constexpr size_t Count   = CountNamed(AllNames);
            static constexpr auto Data      = Compact<E, Count>(AllValues, AllNames);
        };

        constexpr char ToLower(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

        constexpr bool EqualsNoCase(const std::string_view a, const std::string_view b)
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (ToLower(a[i]) != ToLower(b[i]))
                    return false;
            return true;
        }

        constexpr std::string_view Trim(std::string_view s)
        {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
                s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
                s.remove_suffix(1);
            return s;
        }
    } // namespace Detail

    template<typename E>
    constexpr size_t enum_count() noexcept
    {
        return Detail::EnumTable<E>::Count;
    }

    template<typename E>
    inline constexpr size_t enum_count_v = Detail::EnumTable<E>::Count;

    template<typename E>
    constexpr const auto &enum_values() noexcept
    {
        return Detail::EnumTable<E>::Data.values;
    }

    template<typename E>
    constexpr const auto &enum_names() noexcept
    {
        return Detail::EnumTable<E>::Data.names;
    }

    template<typename E>
    constexpr auto enum_entries() noexcept
    {
        constexpr size_t N = enum_count<E>();
        std::array<std::pair<E, std::string_view>, N> out{};
        for (size_t i = 0; i < N; ++i)
            out[i] = {enum_values<E>()[i], enum_names<E>()[i]};
        return out;
    }

    template<typename E>
    constexpr std::string_view enum_type_name() noexcept
    {
        return TypeName<E>();
    }

    template<typename E>
    constexpr std::optional<size_t> enum_index(E value) noexcept
    {
        const auto &vals = enum_values<E>();
        for (size_t i = 0; i < vals.size(); ++i)
            if (vals[i] == value)
                return i;
        return std::nullopt;
    }

    template<typename E>
    constexpr bool enum_contains(E value) noexcept
    {
        return enum_index(value).has_value();
    }

    // Runtime/constexpr value -> name. Needs the enum's values to be known (range, plain-enum detection or
    // AMARANTH_ENUM_VALUES). Empty if the value isn't a named enumerator.
    template<typename E>
    constexpr std::string_view enum_name(E value) noexcept
    {
        if (auto i = enum_index(value))
            return enum_names<E>()[*i];
        return {};
    }

    // Compile-time enumerator -> name, no range or list needed: enum_name<VK_FORMAT_R8G8B8A8_UNORM>().
    // Works for any value of any enum, including sparse ones like 1000156000.
    template<auto V>
    constexpr std::string_view enum_name() noexcept
    {
        static_assert(std::is_enum_v<decltype(V)>, "enum_name<V>() expects an enum value");
        return Detail::EnumNameOf<V>();
    }

    template<typename E>
    constexpr std::optional<E> enum_cast(std::string_view name, bool ignoreCase = false) noexcept
    {
        const auto &names = enum_names<E>();
        for (size_t i = 0; i < names.size(); ++i)
        {
            if (ignoreCase ? Detail::EqualsNoCase(names[i], name) : names[i] == name)
                return enum_values<E>()[i];
        }
        return std::nullopt;
    }

    template<typename E, typename I, typename = std::enable_if_t<std::is_integral_v<I>>>
    constexpr std::optional<E> enum_cast(I raw) noexcept
    {
        for (const auto &vals = enum_values<E>(); const E v: vals)
            if (static_cast<std::underlying_type_t<E>>(v) == static_cast<std::underlying_type_t<E>>(raw))
                return v;
        return std::nullopt;
    }

    template<typename E>
    constexpr auto enum_underlying(E value) noexcept
    {
        return static_cast<std::underlying_type_t<E>>(value);
    }

    // f(E value, std::string_view name) for every enumerator, in value order (list order for AMARANTH_ENUM_VALUES).
    template<typename E, typename F>
    constexpr void enum_for_each(F &&f)
    {
        const auto &vals  = enum_values<E>();
        const auto &names = enum_names<E>();
        for (size_t i = 0; i < vals.size(); ++i)
            f(vals[i], names[i]);
    }

    // "Vertex|Uniform". Unnamed leftover bits are appended as hex ("0x40").
    // Zero returns the name of the zero enumerator if any, else "0".
    template<typename E>
    std::string enum_flags_name(E value, const std::string_view sep = "|")
    {
        static_assert(EnumRange<E>::IsFlags, "enum_flags_name requires AMARANTH_ENUM_FLAGS(E)");
        using U  = std::underlying_type_t<E>;
        using UU = std::make_unsigned_t<U>;

        UU remaining = static_cast<UU>(static_cast<U>(value));
        if (remaining == 0)
        {
            const auto n = enum_name(value);
            return n.empty() ? std::string("0") : std::string(n);
        }

        std::string out;
        const auto &vals  = enum_values<E>();
        const auto &names = enum_names<E>();
        for (size_t i = 0; i < vals.size(); ++i)
        {
            const UU bit = static_cast<UU>(static_cast<U>(vals[i]));
            if (bit != 0 && (remaining & bit) == bit)
            {
                if (!out.empty())
                    out += sep;
                out += names[i];
                remaining = static_cast<UU>(remaining & ~bit);
            }
        }
        if (remaining != 0)
        {
            static constexpr char digits[] = "0123456789abcdef";
            std::string hex;
            for (UU r = remaining; r != 0; r = static_cast<UU>(r >> 4))
                hex.insert(hex.begin(), digits[r & 0xF]);
            if (!out.empty())
                out += sep;
            out += "0x";
            out += hex;
        }
        return out;
    }

    template<typename E>
    std::optional<E> enum_flags_cast(std::string_view text, const char sep = '|', const bool ignoreCase = false)
    {
        static_assert(EnumRange<E>::IsFlags, "enum_flags_cast requires AMARANTH_ENUM_FLAGS(E)");
        using U  = std::underlying_type_t<E>;
        using UU = std::make_unsigned_t<U>;

        UU acc = 0;
        while (true)
        {
            const auto p   = text.find(sep);
            const auto tok = Detail::Trim(text.substr(0, p));
            if (tok.empty())
                return std::nullopt;
            const auto e = enum_cast<E>(tok, ignoreCase);
            if (!e)
                return std::nullopt;
            acc = static_cast<UU>(acc | static_cast<UU>(static_cast<U>(*e)));
            if (p == std::string_view::npos)
                break;
            text.remove_prefix(p + 1);
        }
        return static_cast<E>(static_cast<U>(acc));
    }

    template<typename C, typename M>
    struct FieldInfo
    {
        using ClassType  = C;
        using MemberType = M;

        std::string_view name;
        MemberType ClassType::*ptr;

        template<typename O>
        constexpr decltype(auto) Get(O &&obj) const
        {
            return std::forward<O>(obj).*ptr;
        }
    };

    template<typename C, typename M>
    constexpr FieldInfo<C, M> MakeField(std::string_view name, M C::*ptr) noexcept
    {
        return FieldInfo<C, M>{name, ptr};
    }

    template<typename... Fs>
    constexpr auto MakeFields(Fs... fs)
    {
        return std::make_tuple(fs...);
    }

    namespace Detail
    {
        template<typename T, typename = void>
        struct HasFieldsImpl : std::false_type
        {
        };

        template<typename T>
        struct HasFieldsImpl<T, std::void_t<decltype(T::RTTI_Fields())>> : std::true_type
        {
        };
    } // namespace Detail

    template<typename T>
    inline constexpr bool HasFields = Detail::HasFieldsImpl<std::remove_cv_t<std::remove_reference_t<T>>>::value;

    template<typename T>
    constexpr size_t field_count() noexcept
    {
        static_assert(HasFields<T>, "Type has no AMARANTH_FIELDS declared.");
        return std::tuple_size_v<decltype(std::remove_cv_t<std::remove_reference_t<T>>::RTTI_Fields())>;
    }

    // f(const FieldInfo&) for each field; works on the type alone (no instance).
    template<typename T, typename F>
    constexpr void for_each_field_info(F &&f)
    {
        static_assert(HasFields<T>, "Type has no AMARANTH_FIELDS declared.");
        std::apply([&](const auto &...fi) { (void) (f(fi), ...); },
                   std::remove_cv_t<std::remove_reference_t<T>>::RTTI_Fields());
    }

    // f(string_view name, FieldRef value) for each field.
    template<typename T, typename F>
    constexpr void for_each_field(T &&obj, F &&f)
    {
        static_assert(HasFields<T>, "Type has no AMARANTH_FIELDS declared.");
        std::apply([&](const auto &...fi) { (f(fi.name, fi.Get(obj)), ...); },
                   std::remove_cv_t<std::remove_reference_t<T>>::RTTI_Fields());
    }

    // Calls f(FieldRef) on the field called "name". Returns false if none matches.
    template<typename T, typename F>
    constexpr bool visit_field(T &&obj, std::string_view name, F &&f)
    {
        static_assert(HasFields<T>, "Type has no AMARANTH_FIELDS declared.");
        bool found = false;
        std::apply([&](const auto &...fi)
                   { ((fi.name == name ? (void) ((void) f(fi.Get(obj)), found = true) : (void) 0), ...); },
                   std::remove_cv_t<std::remove_reference_t<T>>::RTTI_Fields());
        return found;
    }
} // namespace Amaranth::Reflection

// Set the probe range for an enum. Place at global scope, before first use.
#define AMARANTH_ENUM_RANGE(EnumType, MinValue, MaxValue)                                                              \
    template<>                                                                                                         \
    struct Amaranth::Reflection::EnumRange<EnumType>                                                                   \
    {                                                                                                                  \
        static constexpr int Min       = (MinValue);                                                                   \
        static constexpr int Max       = (MaxValue);                                                                   \
        static constexpr bool IsFlags  = false;                                                                        \
        static constexpr bool Explicit = true;                                                                         \
    };

// Mark an enum as a bit-flag enum (needs a fixed underlying type). Place at global scope, before first use.
#define AMARANTH_ENUM_FLAGS(EnumType)                                                                                  \
    template<>                                                                                                         \
    struct Amaranth::Reflection::EnumRange<EnumType>                                                                   \
    {                                                                                                                  \
        static constexpr int Min       = 0;                                                                            \
        static constexpr int Max       = 0;                                                                            \
        static constexpr bool IsFlags  = true;                                                                         \
        static constexpr bool Explicit = true;                                                                         \
    };

// Sparse enums (VkFormat, VkResult, ...): list the enumerators explicitly; names come from the compiler.
// Place at global scope, before first use.
#define AMARANTH_ENUM_VALUES(EnumType, ...)                                                                            \
    template<>                                                                                                         \
    struct Amaranth::Reflection::EnumList<EnumType>                                                                    \
    {                                                                                                                  \
        static constexpr bool Present      = true;                                                                     \
        static constexpr EnumType Values[] = {__VA_ARGS__};                                                            \
        static constexpr size_t Count      = sizeof(Values) / sizeof(Values[0]);                                       \
    };

// Inside a class that has AMARANTH_TYPE_INFO / AMARANTH_RTTI / AMARANTH_RTTI_BASE:
//   AMARANTH_FIELDS(AMARANTH_FIELD(m_a), AMARANTH_FIELD(m_b))
#define AMARANTH_FIELD(member) ::Amaranth::Reflection::MakeField(#member, &RTTI_ThisType::member)

#define AMARANTH_FIELDS(...)                                                                                           \
public:                                                                                                                \
    static constexpr auto RTTI_Fields() { return ::Amaranth::Reflection::MakeFields(__VA_ARGS__); }
