#pragma once
//
// SF Engine :: Reflection :: RTTI.h
//
// Usage:
//
//   class ISFERenderpass
//   {
//       AMARANTH_RTTI_BASE(ISFERenderpass)
//   public:
//       virtual ~ISFERenderpass() = default;
//       virtual void Execute() = 0;
//   };
//
//   class ComputeSFERenderpass : public ISFERenderpass
//   {
//       AMARANTH_RTTI(ComputeSFERenderpass, ISFERenderpass)
//   public:
//       void Execute() override { /* ... */ }
//   };
//
//   class AtmosphereLUTPass : public ComputeSFERenderpass
//   {
//       AMARANTH_RTTI(AtmosphereLUTPass, ComputeSFERenderpass)
//   public:
//       void Bake() { /* ... */ }
//   };
//
// Rules:
//   - Exactly one AMARANTH_RTTI_BASE per hierarchy, at the root (the class that
//     first declares the virtual interface). The root must have a virtual
//     destructor (add it yourself alongside the macro, as above).
//   - Every derived class uses AMARANTH_RTTI(ClassName, Base1[, Base2, ...]) and
//     lists ALL of its direct bases that themselves use AMARANTH_RTTI/AMARANTH_RTTI_BASE.
//     Multiple inheritance is fully supported.
//   - Put the macro as the first line in the class body; it opens with
//     `public:` and closes with `private:`, so anything you write below it
//     defaults back to private as normal.
//
#include "TypeId.hpp"

namespace Amaranth::Reflection::Detail
{
    // Fold-expression OR across an arbitrary number of direct bases.
    // Empty pack case intentionally not supported here -- AMARANTH_RTTI always
    // requires >=1 base; use AMARANTH_RTTI_BASE for the hierarchy root instead.
    template<typename... Bases>
    constexpr bool AnyBaseIsTypeOf(::Amaranth::Reflection::TypeId id)
    {
        static_assert(sizeof...(Bases) > 0,
                      "AMARANTH_RTTI requires at least one base class. Use AMARANTH_RTTI_BASE for the hierarchy root.");
        return (Bases::RTTI_IsTypeOfStatic(id) || ...);
    }
} // namespace Amaranth::Reflection::Detail

// Lightweight, non-virtual: just gives a plain struct a TypeId + name so it
// can be registered with SerializeContext. Use this for data-only types that
// aren't part of a polymorphic hierarchy (shader constant blocks, POD structs).
// Zero runtime cost -- no vtable added. Ends in `public:` (not `private:`)
// since these types are typically plain structs with public members.
#define AMARANTH_TYPE_INFO(ClassName)                                                                                  \
public:                                                                                                                \
    using RTTI_ThisType = ClassName;                                                                                   \
    static constexpr ::Amaranth::Reflection::TypeId RTTI_Type()                                                        \
    {                                                                                                                  \
        return ::Amaranth::Reflection::GetTypeId<ClassName>();                                                         \
    }                                                                                                                  \
    static constexpr const char *RTTI_TypeName() { return #ClassName; }                                                \
                                                                                                                       \
public:

// Declares the root of an RTTI hierarchy.
#define AMARANTH_RTTI_BASE(ClassName)                                                                                  \
public:                                                                                                                \
    using RTTI_ThisType = ClassName;                                                                                   \
    static constexpr ::Amaranth::Reflection::TypeId RTTI_Type()                                                        \
    {                                                                                                                  \
        return ::Amaranth::Reflection::GetTypeId<ClassName>();                                                         \
    }                                                                                                                  \
    static constexpr const char *RTTI_TypeName() { return #ClassName; }                                                \
    static bool RTTI_IsTypeOfStatic(::Amaranth::Reflection::TypeId id) { return id == RTTI_Type(); }                   \
    virtual ::Amaranth::Reflection::TypeId RTTI_GetType() const { return RTTI_Type(); }                                \
    virtual const char *RTTI_GetTypeName() const { return RTTI_TypeName(); }                                           \
    virtual bool RTTI_IsTypeOf(::Amaranth::Reflection::TypeId id) const { return RTTI_IsTypeOfStatic(id); }            \
                                                                                                                       \
private:

// Declares a derived node in an RTTI hierarchy. List every direct base
// that itself carries AMARANTH_RTTI / AMARANTH_RTTI_BASE.
#define AMARANTH_RTTI(ClassName, ...)                                                                                  \
public:                                                                                                                \
    using RTTI_ThisType = ClassName;                                                                                   \
    static constexpr ::Amaranth::Reflection::TypeId RTTI_Type()                                                        \
    {                                                                                                                  \
        return ::Amaranth::Reflection::GetTypeId<ClassName>();                                                         \
    }                                                                                                                  \
    static constexpr const char *RTTI_TypeName() { return #ClassName; }                                                \
    static bool RTTI_IsTypeOfStatic(::Amaranth::Reflection::TypeId id)                                                 \
    {                                                                                                                  \
        return id == RTTI_Type() || ::Amaranth::Reflection::Detail::AnyBaseIsTypeOf<__VA_ARGS__>(id);                  \
    }                                                                                                                  \
    ::Amaranth::Reflection::TypeId RTTI_GetType() const override { return RTTI_Type(); }                               \
    const char *RTTI_GetTypeName() const override { return RTTI_TypeName(); }                                          \
    bool RTTI_IsTypeOf(::Amaranth::Reflection::TypeId id) const override { return RTTI_IsTypeOfStatic(id); }           \
                                                                                                                       \
private:
