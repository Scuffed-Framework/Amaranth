/******************************************************************************/
/* Math.hpp                                                                   */
/******************************************************************************/
/*                            This file is part of                            */
/*                            Amaranth Game Engine                            */
/******************************************************************************/
/* MIT License                                                                */
/*                                                                            */
/* Copyright (c) 2025-present Noah Lee                                        */
/*                                                                            */
/* May all those that this source may reach be blessed by the LORD and find   */
/* peace and joy in life.                                                     */
/* Everyone who drinks of this water will be thirsty again; but whoever       */
/* drinks of the water that I will give him shall never thirst; John 4:13-14  */
/*                                                                            */
/* Permission is hereby granted, free of charge, to any person obtaining a    */
/* copy of this software and associated documentation files (the "Software"), */
/* to deal in the Software without restriction, including without limitation  */
/* the rights to use, copy, modify, merge, publish, distribute, sublicense,   */
/* and/or sell copies of the Software, and to permit persons to whom the      */
/* Software is furnished to do so, subject to the following conditions:       */
/*                                                                            */
/* The above copyright notice and this permission notice shall be included in */
/* all copies or substantial portions of the Software.                        */
/*                                                                            */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS    */
/* OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF                 */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.     */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY       */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT  */
/* OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE      */
/* OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                              */
/******************************************************************************/
#pragma once

#include <algorithm>
#include <cmath>
#include <concepts>
#include <functional>
#include <limits>
#include <numbers>
#include <random>

#include <glm/gtx/compatibility.hpp>

// cuz syntax highlights ig
#define Std430
#define Std140 alignas(16)

namespace Amaranth
{
    inline constexpr auto Pi       = std::numbers::pi;
    inline constexpr auto TwoPi    = 2.0 * Pi;
    inline constexpr auto HalfPi   = 0.5f * Pi;
    inline constexpr auto DegToRad = Pi / 180.0f;
    inline constexpr auto RadToDeg = 180.0f / Pi;

    /**
     * @brief Concept for arithmetic types
     */
    template<typename T>
    concept Arithmetic = std::is_arithmetic_v<T>;

    /**
     * @brief Concept for floating point types
     */
    template<typename T>
    concept FloatingPoint = std::is_floating_point_v<T>;

    /**
     * @brief Concept for integral types
     */
    template<typename T>
    concept Integral = std::is_integral_v<T>;

    /**
     * @brief Signed integral types
     */
    template<typename T>
    concept SignedIntegral = Integral<T> && std::signed_integral<T>;

    /**
     * @brief Unsigned integral types
     */
    template<typename T>
    concept UnsignedIntegral = Integral<T> && std::unsigned_integral<T>;

    /**
     * @brief Boolean type only
     */
    template<typename T>
    concept Boolean = std::same_as<std::remove_cvref_t<T>, bool>;

    /**
     * @brief Excludes bool from arithmetic
     */
    template<typename T>
    concept Numeric = Arithmetic<T> && !Boolean<T>;

    template<typename T>
    concept Enum = std::is_enum_v<T>;

    template<typename T>
    concept Trivial = std::is_trivial_v<T>;

    template<typename T>
    concept POD = std::is_standard_layout_v<T> && std::is_trivial_v<T>;

    template<typename T>
    concept Real = std::integral<T> || std::floating_point<T>;

    template<typename T>
    struct Fraction
    {
        T numerator;
        T denominator;
    };
    template<typename T>
    concept Rational = requires(T v) {
        { v.numerator } -> std::integral;
        { v.denominator } -> std::integral;
    };

    /**
     * @brief Class that holds various mathematical functions and constants
     */
    class Mathematics
    {
    public:
        // Use C++20 mathematical constants (more precise)
        template<FloatingPoint T = float>
        static constexpr T PI = std::numbers::pi_v<T>;

        template<FloatingPoint T = float>
        static constexpr T TAU = std::numbers::pi_v<T> * T(2); // 2π

        template<FloatingPoint T = float>
        static constexpr T E = std::numbers::e_v<T>;

        template<FloatingPoint T = float>
        static constexpr T GOLDEN_RATIO = T(1.618033988749894848204586834365638117720309179805762862135);

        template<FloatingPoint T = float>
        static constexpr T SQRT2 = std::numbers::sqrt2_v<T>;

        template<FloatingPoint T = float>
        static constexpr T SQRT3 = std::numbers::sqrt3_v<T>;

        // Default epsilon for floating point comparisons
        template<FloatingPoint T = float>
        static constexpr T EPSILON = std::numeric_limits<T>::epsilon();

        Mathematics() = delete;

        /**
         * @brief Get thread-local random number generator
         */
        static std::mt19937 &GetRNG()
        {
            thread_local std::mt19937 rng(std::random_device{}());
            return rng;
        }

        /**
         * @brief Generates a random value from between a range
         * @param min The min value
         * @param max The max value
         * @return The randomly selected value within the range
         */
        template<FloatingPoint T = float>
        static T Random(T min = T(0), T max = T(1))
        {
            std::uniform_real_distribution<T> dist(min, max);
            return dist(GetRNG());
        }

        /**
         * @brief Generates a random integer value from between a range
         * @param min The min value (inclusive)
         * @param max The max value (inclusive)
         * @return The randomly selected value within the range
         */
        template<std::integral T>
        static T RandomInt(T min, T max)
        {
            std::uniform_int_distribution<T> dist(min, max);
            return dist(GetRNG());
        }

        /**
         * @brief Generates a value from a normal distribution using Box-Muller
         * @param mean The mean of the distribution
         * @param standardDeviation The standard deviation of the distribution
         * @return A normally distributed value
         */
        template<FloatingPoint T = float>
        static T RandomNormal(T mean = T(0), T standardDeviation = T(1))
        {
            std::normal_distribution<T> dist(mean, standardDeviation);
            return dist(GetRNG());
        }

        /**
         * @brief Creates a number between two numbers, logarithmic distribution
         * @param min The min value
         * @param max The max value
         * @return The final random number
         */
        template<FloatingPoint T = float>
        static T RandomLog(T min, T max)
        {
            auto logMin = log(min);
            auto logMax = log(max);
            auto scale  = Random<T>();
            return exp(logMin + scale * (logMax - logMin));
        }

        /**
         * @brief Template that creates a number between two min in max, uniform distribution
         * @param Min The min value
         * @param Max The max value
         * @return The final random number
         */
        template<typename T>
            requires(std::is_integral_v<T> || std::is_floating_point_v<T>)
        [[nodiscard]] static T Rand(T Min, T Max)
        {
            thread_local std::mt19937_64 Generator(std::random_device{}());

            if constexpr (std::is_integral_v<T>)
            {
                std::uniform_int_distribution<T> Dist(Min, Max);
                return Dist(Generator);
            } else
            {
                std::uniform_real_distribution<T> Dist(Min, Max);
                return Dist(Generator);
            }
        }

        /**
         * @brief Converts degrees to radians
         * @param degrees The degrees value
         * @return The radians value
         */
        template<Arithmetic T>
        static constexpr auto Radians(T degrees) noexcept
        {
            using Result = std::conditional_t<std::is_floating_point_v<T>, T, double>;
            return static_cast<Result>(degrees) * PI<Result> / Result(180);
        }

        /**
         * @brief Converts radians to degrees
         * @param radians The radians value
         * @return The degrees value
         */
        template<Arithmetic T>
        static constexpr auto Degrees(T radians) noexcept
        {
            using Result = std::conditional_t<std::is_floating_point_v<T>, T, double>;
            return static_cast<Result>(radians) * Result(180) / PI<Result>;
        }

        /**
         * @brief Normalizes an angle into the range of 0-360
         * @param degrees The source angle
         * @return The normalized angle
         */
        template<FloatingPoint T = float>
        static T WrapDegrees(T degrees) noexcept
        {
            degrees = fmod(degrees, T(360));
            if (degrees < T(0))
                degrees += T(360);
            return degrees;
        }

        /**
         * @brief Normalizes an angle into the range of -180 to 180
         * @param degrees The source angle
         * @return The normalized angle
         */
        template<FloatingPoint T = float>
        static T WrapDegreesSigned(T degrees) noexcept
        {
            degrees = WrapDegrees(degrees);
            if (degrees > T(180))
                degrees -= T(360);
            return degrees;
        }

        /**
         * @brief Normalizes an angle into the range of 0-2π
         * @param radians The source angle
         * @return The normalized angle
         */
        template<FloatingPoint T = float>
        static T WrapRadians(T radians) noexcept
        {
            radians = fmod(radians, TAU<T>);
            if (radians < T(0))
                radians += TAU<T>;
            return radians;
        }

        /**
         * @brief Normalizes an angle into the range of -π to π
         * @param radians The source angle
         * @return The normalized angle
         */
        template<FloatingPoint T = float>
        static T WrapRadiansSigned(T radians) noexcept
        {
            radians = WrapRadians(radians);
            if (radians > PI<T>)
                radians -= TAU<T>;
            return radians;
        }

        /**
         * @brief Rounds a value to a number of decimal places
         * @param value The value to round
         * @param places Number of decimal places
         * @return The rounded value
         */
        template<FloatingPoint T = float>
        static T RoundToPlaces(T value, int32_t places)
        {
            T multiplier = pow(T(10), places);
            return std::round(value * multiplier) / multiplier;
        }

        /**
         * @brief Floors the value if less than the minimum threshold
         * @param threshold The minimum threshold
         * @param value The value
         * @return Value with deadband applied
         */
        template<Arithmetic T>
        static constexpr T Deadband(T threshold, T value) noexcept
        {
            return std::abs(value) >= std::abs(threshold) ? value : T(0);
        }

        /**
         * @brief Checks if two values are almost equal within epsilon
         * @param a The first value
         * @param b The second value
         * @param epsilon The tolerance (default uses type's epsilon)
         * @return True if values are almost equal
         */
        template<FloatingPoint T>
        static constexpr bool AlmostEqual(T a, T b, T epsilon = EPSILON<T>) noexcept
        {
            return std::abs(a - b) <= epsilon * std::max({T(1), std::abs(a), std::abs(b)});
        }

        /**
         * @brief Checks if a value is approximately zero
         * @param value The value to check
         * @param epsilon The tolerance
         * @return True if value is approximately zero
         */
        template<FloatingPoint T>
        static constexpr bool IsZero(T value, T epsilon = EPSILON<T>) noexcept
        {
            return std::abs(value) <= epsilon;
        }

        /**
         * @brief Gradually changes a value towards a target
         * @param current The current value
         * @param target The target value
         * @param rate The interpolation rate (0-1)
         * @return The changed value
         */
        template<Arithmetic T, FloatingPoint K = float>
        static constexpr auto SmoothDamp(T current, T target, K rate) noexcept
        {
            return current + (target - current) * rate;
        }

        /**
         * @brief Linear interpolation between two values
         * @param a The first value
         * @param b The second value
         * @param t The interpolation factor (0-1)
         * @return The interpolated value
         */
        template<Arithmetic T, FloatingPoint K = float>
        static constexpr auto Lerp(T a, T b, K t) noexcept
        {
            return a + (b - a) * t;
        }

        /**
         * @brief Inverse linear interpolation (find t given a, b, and value)
         * @param a The first value
         * @param b The second value
         * @param value The value between a and b
         * @return The interpolation factor
         */
        template<Arithmetic T>
        static constexpr auto InverseLerp(T a, T b, T value) noexcept
        {
            using Result = std::conditional_t<std::is_floating_point_v<T>, T, double>;
            if (a == b)
                return Result(0);
            return (value - a) / static_cast<Result>(b - a);
        }

        /**
         * @brief Cosine interpolation between two values
         * @param a The first value
         * @param b The second value
         * @param t The blend factor (0-1)
         * @return The interpolated value
         */
        template<Arithmetic T, FloatingPoint K = float>
        static auto CosLerp(T a, T b, K t)
        {
            K mu = (K(1) - cos(t * PI<K>)) / K(2);
            return Lerp(a, b, mu);
        }

        /**
         * @brief Smooth Hermite interpolation (smoothstep)
         * @param edge0 The lower edge
         * @param edge1 The upper edge
         * @param x The value to interpolate
         * @return The smoothly interpolated value
         */
        template<FloatingPoint T = float>
        static constexpr T Smoothstep(T edge0, T edge1, T x) noexcept
        {
            T t = std::clamp((x - edge0) / (edge1 - edge0), T(0), T(1));
            return t * t * (T(3) - T(2) * t);
        }

        /**
         * @brief Smoother interpolation than smoothstep (smootherstep)
         * @param edge0 The lower edge
         * @param edge1 The upper edge
         * @param x The value to interpolate
         * @return The smoothly interpolated value
         */
        template<FloatingPoint T = float>
        static constexpr T SmootherStep(T edge0, T edge1, T x) noexcept
        {
            T t = std::clamp((x - edge0) / (edge1 - edge0), T(0), T(1));
            return t * t * t * (t * (t * T(6) - T(15)) + T(10));
        }

        /**
         * @brief Remap a value from one range to another
         * @param value The value to remap
         * @param fromMin The source range minimum
         * @param fromMax The source range maximum
         * @param toMin The target range minimum
         * @param toMax The target range maximum
         * @return The remapped value
         */
        template<Arithmetic T>
        static constexpr auto Remap(T value, T fromMin, T fromMax, T toMin, T toMax) noexcept
        {
            using Result = std::conditional_t<std::is_floating_point_v<T>, T, double>;
            Result t     = InverseLerp(fromMin, fromMax, value);
            return Lerp(toMin, toMax, t);
        }

        /**
         * @brief Clamp a value between min and max
         * @param value The value to clamp
         * @param min The minimum value
         * @param max The maximum value
         * @return The clamped value
         */
        template<Arithmetic T>
        static constexpr T Clamp(T value, T min, T max) noexcept
        {
            return std::clamp(value, min, max);
        }

        /**
         * @brief Clamp a value between 0 and 1
         * @param value The value to clamp
         * @return The clamped value
         */
        template<Arithmetic T>
        static constexpr auto Saturate(T value) noexcept
        {
            using Result = std::conditional_t<std::is_floating_point_v<T>, T, double>;
            return std::clamp(static_cast<Result>(value), Result(0), Result(1));
        }

        /**
         * @brief Calculate cosine from sine and angle
         * @param sin The sine value
         * @param angle The angle in radians
         * @return The cosine value
         */
        template<FloatingPoint T = float>
        static T CosFromSin(T sin, T angle)
        {
            T cos             = sqrt(T(1) - sin * sin);
            T normalizedAngle = WrapRadians(angle + PI<T> / T(2));
            return (normalizedAngle >= PI<T>) ? -cos : cos;
        }

        /**
         * @brief Fast power function for integer exponents
         * @param base The base value
         * @param exponent The integer exponent
         * @return base^exponent
         */
        template<Arithmetic T>
        static constexpr T Pow(T base, int exponent) noexcept
        {
            if (exponent == 0)
                return T(1);
            if (exponent < 0)
                return T(1) / Pow(base, -exponent);

            T result       = T(1);
            T currentPower = base;

            while (exponent > 0)
            {
                if (exponent & 1)
                    result *= currentPower;
                currentPower *= currentPower;
                exponent >>= 1;
            }

            return result;
        }

        /**
         * @brief Sign function (-1, 0, or 1)
         * @param value The value
         * @return -1 if negative, 0 if zero, 1 if positive
         */
        template<Arithmetic T>
        static constexpr int Sign(T value) noexcept
        {
            return (T(0) < value) - (value < T(0));
        }

        /**
         * @brief Ping-pong value between 0 and length
         * @param t The value
         * @param length The length of the ping-pong
         * @return The ping-ponged value
         */
        template<FloatingPoint T = float>
        static T PingPong(T t, T length) noexcept
        {
            t = fmod(t, length * T(2));
            return length - abs(t - length);
        }

        /**
         * @brief Move towards a target value with max delta
         * @param current Current value
         * @param target Target value
         * @param maxDelta Maximum change per call
         * @return The new value
         */
        template<Arithmetic T>
        static constexpr T MoveTowards(T current, T target, T maxDelta) noexcept
        {
            if (abs(target - current) <= maxDelta)
                return target;
            return current + Sign(target - current) * maxDelta;
        }

        /**
         * @brief Combines a seed with a hash value
         * @param seed The seed to modify
         * @param v The value to hash
         */
        template<typename T>
        static void HashCombine(std::size_t &seed, const T &v) noexcept
        {
            std::hash<T> hasher;
            seed ^= hasher(v) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
        }

        /**
         * @brief Hash multiple values together
         * @param args Values to hash
         * @return Combined hash
         */
        template<typename... Args>
        static std::size_t Hash(const Args &...args) noexcept
        {
            std::size_t seed = 0;
            (HashCombine(seed, args), ...);
            return seed;
        }

        template<Arithmetic Int_T>
        static constexpr Int_T CeilDiv(Int_T x, Int_T y)
        {
            return (x + y - 1) / y;
        }
    };

    using glm::abs;
    using glm::acos;
    using glm::acosh;
    using glm::all;
    using glm::any;
    using glm::asin;
    using glm::asinh;
    using glm::atan;
    using glm::atanh;
    using glm::bitCount;
    using glm::bitfieldExtract;
    using glm::bitfieldInsert;
    using glm::bitfieldReverse;
    using glm::ceil;
    using glm::clamp;
    using glm::cos;
    using glm::cosh;
    using glm::cross;
    using glm::degrees;
    using glm::determinant;
    using glm::distance;
    using glm::dot;
    using glm::equal;
    using glm::exp;
    using glm::exp2;
    using glm::faceforward;
    using glm::findLSB;
    using glm::findMSB;
    using glm::floatBitsToInt;
    using glm::floatBitsToUint;
    using glm::floor;
    using glm::fma;
    using glm::fract;
    using glm::frexp;
    using glm::greaterThan;
    using glm::greaterThanEqual;
    using glm::imulExtended;
    using glm::intBitsToFloat;
    using glm::inverse;
    using glm::inversesqrt;
    using glm::isinf;
    using glm::isnan;
    using glm::ldexp;
    using glm::length;
    using glm::lessThan;
    using glm::lessThanEqual;
    using glm::log;
    using glm::log2;
    using glm::matrixCompMult;
    using glm::max;
    using glm::min;
    using glm::mix;
    using glm::mod;
    using glm::modf;
    using glm::normalize;
    using glm::not_;
    using glm::notEqual;
    using glm::outerProduct;
    using glm::packDouble2x32;
    using glm::packHalf2x16;
    using glm::packSnorm2x16;
    using glm::packSnorm4x8;
    using glm::packUnorm2x16;
    using glm::packUnorm4x8;
    using glm::pow;
    using glm::radians;
    using glm::reflect;
    using glm::refract;
    using glm::round;
    using glm::roundEven;
    using glm::sign;
    using glm::sin;
    using glm::sinh;
    using glm::smoothstep;
    using glm::sqrt;
    using glm::step;
    using glm::tan;
    using glm::tanh;
    using glm::transpose;
    using glm::trunc;
    using glm::uaddCarry;
    using glm::uintBitsToFloat;
    using glm::umulExtended;
    using glm::unpackDouble2x32;
    using glm::unpackHalf2x16;
    using glm::unpackSnorm2x16;
    using glm::unpackSnorm4x8;
    using glm::unpackUnorm2x16;
    using glm::unpackUnorm4x8;
    using glm::usubBorrow;

    using glm::double2;
    using glm::double2x2;
    using glm::double2x3;
    using glm::double2x4;
    using glm::double3;
    using glm::double3x2;
    using glm::double3x3;
    using glm::double3x4;
    using glm::double4;
    using glm::double4x2;
    using glm::double4x3;
    using glm::double4x4;

    using glm::int2;
    using glm::int2x2;
    using glm::int2x3;
    using glm::int2x4;
    using glm::int3;
    using glm::int3x2;
    using glm::int3x3;
    using glm::int3x4;
    using glm::int4;
    using glm::int4x2;
    using glm::int4x3;
    using glm::int4x4;

    using glm::float2;
    using glm::float2x2;
    using glm::float2x3;
    using glm::float2x4;
    using glm::float3;
    using glm::float3x2;
    using glm::float3x3;
    using glm::float3x4;
    using glm::float4;
    using glm::float4x2;
    using glm::float4x3;
    using glm::float4x4;

    using glm::bool2;
    using glm::bool2x2;
    using glm::bool2x3;
    using glm::bool2x4;
    using glm::bool3;
    using glm::bool3x2;
    using glm::bool3x3;
    using glm::bool3x4;
    using glm::bool4;
    using glm::bool4x2;
    using glm::bool4x3;
    using glm::bool4x4;

    using LongDouble2   = glm::vec<2, long double, glm::qualifier::highp>;
    using LongDouble3   = glm::vec<3, long double, glm::qualifier::highp>;
    using LongDouble4   = glm::vec<4, long double, glm::qualifier::highp>;
    using LongDouble2x2 = glm::mat<2, 2, long double, glm::qualifier::highp>;
    using LongDouble2x3 = glm::mat<2, 3, long double, glm::qualifier::highp>;
    using LongDouble2x4 = glm::mat<2, 4, long double, glm::qualifier::highp>;
    using LongDouble3x2 = glm::mat<3, 2, long double, glm::qualifier::highp>;
    using LongDouble3x3 = glm::mat<3, 3, long double, glm::qualifier::highp>;
    using LongDouble3x4 = glm::mat<3, 4, long double, glm::qualifier::highp>;
    using LongDouble4x2 = glm::mat<4, 2, long double, glm::qualifier::highp>;
    using LongDouble4x3 = glm::mat<4, 3, long double, glm::qualifier::highp>;
    using LongDouble4x4 = glm::mat<4, 4, long double, glm::qualifier::highp>;

#define AMARANTH_DEFINE_VEC_TYPES(N)                                                                                   \
    using Vec##N     = glm::vec<N, float>;                                                                             \
    using DVec##N    = glm::vec<N, double>;                                                                            \
    using IVec##N    = glm::vec<N, int>;                                                                               \
    using UVec##N    = glm::vec<N, unsigned int>;                                                                      \
    using BVec##N    = glm::vec<N, bool>;                                                                              \
    using TVec##N    = glm::vec<N, std::uint16_t>;                                                                     \
    using I8Vec##N   = glm::vec<N, std::int8_t>;                                                                       \
    using I16Vec##N  = glm::vec<N, std::int16_t>;                                                                      \
    using I32Vec##N  = glm::vec<N, std::int32_t>;                                                                      \
    using I64Vec##N  = glm::vec<N, std::int64_t>;                                                                      \
    using Ui8Vec##N  = glm::vec<N, std::uint8_t>;                                                                      \
    using Ui16Vec##N = glm::vec<N, std::uint16_t>;                                                                     \
    using Ui32Vec##N = glm::vec<N, std::uint32_t>;                                                                     \
    using Ui64Vec##N = glm::vec<N, std::uint64_t>;                                                                     \
    inline TVec##N MakeTVec##N(std::uint16_t v) noexcept { return TVec##N(v); }

    AMARANTH_DEFINE_VEC_TYPES(2)
    AMARANTH_DEFINE_VEC_TYPES(3)
    AMARANTH_DEFINE_VEC_TYPES(4)

    inline TVec2 MakeTVec2(std::uint16_t x, std::uint16_t y) noexcept { return {x, y}; }

// ---------------------------------------------------------------------------
// Mixed-type operators. Works for any dimension because glm's converting
// constructors handle IVecN(UVecN) etc. Result type R is the "wider" side.
// ---------------------------------------------------------------------------
#define AMARANTH_DEFINE_MIXED_OP(OP, A, B, R)                                                                          \
    inline R operator OP(const A &lhs, const B &rhs) noexcept { return R(lhs) OP R(rhs); }

// Both orderings for one operator
#define AMARANTH_DEFINE_MIXED_OP_SYM(OP, A, B, R)                                                                      \
    AMARANTH_DEFINE_MIXED_OP(OP, A, B, R)                                                                              \
    AMARANTH_DEFINE_MIXED_OP(OP, B, A, R)

// All four arithmetic operators for a pair of types
#define AMARANTH_DEFINE_MIXED_ARITH(A, B, R)                                                                           \
    AMARANTH_DEFINE_MIXED_OP_SYM(+, A, B, R)                                                                           \
    AMARANTH_DEFINE_MIXED_OP_SYM(-, A, B, R)                                                                           \
    AMARANTH_DEFINE_MIXED_OP_SYM(*, A, B, R)                                                                           \
    AMARANTH_DEFINE_MIXED_OP_SYM(/, A, B, R)

// Signed/unsigned mixing -> signed result, for each dimension
#define AMARANTH_DEFINE_INT_MIXING(N) AMARANTH_DEFINE_MIXED_ARITH(IVec##N, UVec##N, IVec##N)

    AMARANTH_DEFINE_INT_MIXING(2)
    AMARANTH_DEFINE_INT_MIXING(3)
    AMARANTH_DEFINE_INT_MIXING(4)

    // Float/int mixing -> float result, if you want it
#define AMARANTH_DEFINE_FLOAT_MIXING(N)                                                                                \
    AMARANTH_DEFINE_MIXED_ARITH(Vec##N, IVec##N, Vec##N)                                                               \
    AMARANTH_DEFINE_MIXED_ARITH(Vec##N, UVec##N, Vec##N)

    AMARANTH_DEFINE_FLOAT_MIXING(2)
    AMARANTH_DEFINE_FLOAT_MIXING(3)
    AMARANTH_DEFINE_FLOAT_MIXING(4)

#undef AMARANTH_DEFINE_FLOAT_MIXING
#undef AMARANTH_DEFINE_INT_MIXING
#undef AMARANTH_DEFINE_MIXED_ARITH
#undef AMARANTH_DEFINE_MIXED_OP_SYM
#undef AMARANTH_DEFINE_MIXED_OP
#undef AMARANTH_DEFINE_VEC_TYPES


    template<typename T, typename S>
    inline constexpr bool SFScalarOk =
            std::is_arithmetic_v<S> && !std::is_same_v<T, S> && (std::is_floating_point_v<T> || std::is_integral_v<S>);

#define AMARANTH_DEFINE_VEC_SCALAR_OP(OP)                                                                              \
    template<glm::length_t L, typename T, glm::qualifier Q, typename S, std::enable_if_t<SFScalarOk<T, S>, int> = 0>   \
    inline glm::vec<L, T, Q> operator OP(const glm::vec<L, T, Q> &v, S s) noexcept                                     \
    {                                                                                                                  \
        return v OP static_cast<T>(s);                                                                                 \
    }                                                                                                                  \
    template<glm::length_t L, typename T, glm::qualifier Q, typename S, std::enable_if_t<SFScalarOk<T, S>, int> = 0>   \
    inline glm::vec<L, T, Q> operator OP(S s, const glm::vec<L, T, Q> &v) noexcept                                     \
    {                                                                                                                  \
        return static_cast<T>(s) OP v;                                                                                 \
    }

    AMARANTH_DEFINE_VEC_SCALAR_OP(+)
    AMARANTH_DEFINE_VEC_SCALAR_OP(-)
    AMARANTH_DEFINE_VEC_SCALAR_OP(*)
    AMARANTH_DEFINE_VEC_SCALAR_OP(/)

#undef AMARANTH_DEFINE_VEC_SCALAR_OP

    using Quaternion = glm::quat;

#define AMARANTH_DEFINE_MAT_TYPES(C, R)                                                                                \
    using Mat##C##x##R  = glm::mat<C, R, float>;                                                                       \
    using DMat##C##x##R = glm::mat<C, R, double>;

#define AMARANTH_DEFINE_SQUARE_MAT_TYPES(N)                                                                            \
    AMARANTH_DEFINE_MAT_TYPES(N, N)                                                                                    \
    using Mat##N  = Mat##N##x##N;                                                                                      \
    using DMat##N = DMat##N##x##N;

    AMARANTH_DEFINE_SQUARE_MAT_TYPES(2)
    AMARANTH_DEFINE_SQUARE_MAT_TYPES(3)
    AMARANTH_DEFINE_SQUARE_MAT_TYPES(4)

    AMARANTH_DEFINE_MAT_TYPES(2, 3)
    AMARANTH_DEFINE_MAT_TYPES(2, 4)
    AMARANTH_DEFINE_MAT_TYPES(3, 2)
    AMARANTH_DEFINE_MAT_TYPES(3, 4)
    AMARANTH_DEFINE_MAT_TYPES(4, 2)
    AMARANTH_DEFINE_MAT_TYPES(4, 3)

// ---------------------------------------------------------------------------
// Mixed float/double operators (square matrices). GLM has explicit converting
// constructors between mat types, so we promote to double and operate there.
// Requires the Vec types from your vector header for the mat*vec overloads.
// ---------------------------------------------------------------------------
#define AMARANTH_DEFINE_MIXED_MAT_OP(OP, A, B, R)                                                                      \
    inline R operator OP(const A &lhs, const B &rhs) noexcept { return R(lhs) OP R(rhs); }

#define AMARANTH_DEFINE_MIXED_MAT_OP_SYM(OP, A, B, R)                                                                  \
    AMARANTH_DEFINE_MIXED_MAT_OP(OP, A, B, R)                                                                          \
    AMARANTH_DEFINE_MIXED_MAT_OP(OP, B, A, R)

// +, -, and * (matrix multiply) between Mat<N> and DMat<N> -> DMat<N>
#define AMARANTH_DEFINE_MIXED_MAT_ARITH(N)                                                                             \
    AMARANTH_DEFINE_MIXED_MAT_OP_SYM(+, Mat##N, DMat##N, DMat##N)                                                      \
    AMARANTH_DEFINE_MIXED_MAT_OP_SYM(-, Mat##N, DMat##N, DMat##N)                                                      \
    AMARANTH_DEFINE_MIXED_MAT_OP_SYM(*, Mat##N, DMat##N, DMat##N)

// Mat<N> * DVec<N> and DMat<N> * Vec<N> -> DVec<N>
#define AMARANTH_DEFINE_MIXED_MAT_VEC(N)                                                                               \
    inline DVec##N operator*(const Mat##N &m, const DVec##N &v) noexcept { return DMat##N(m) * v; }                    \
    inline DVec##N operator*(const DMat##N &m, const Vec##N &v) noexcept { return m * DVec##N(v); }

    AMARANTH_DEFINE_MIXED_MAT_ARITH(2)
    AMARANTH_DEFINE_MIXED_MAT_ARITH(3)
    AMARANTH_DEFINE_MIXED_MAT_ARITH(4)

    AMARANTH_DEFINE_MIXED_MAT_VEC(2)
    AMARANTH_DEFINE_MIXED_MAT_VEC(3)
    AMARANTH_DEFINE_MIXED_MAT_VEC(4)

#undef AMARANTH_DEFINE_MIXED_MAT_VEC
#undef AMARANTH_DEFINE_MIXED_MAT_ARITH
#undef AMARANTH_DEFINE_MIXED_MAT_OP_SYM
#undef AMARANTH_DEFINE_MIXED_MAT_OP
#undef AMARANTH_DEFINE_SQUARE_MAT_TYPES
#undef AMARANTH_DEFINE_MAT_TYPES

} // namespace Amaranth

template<>
struct std::hash<Amaranth::Quaternion>
{
    size_t operator()(const Amaranth::Quaternion &matrix) const noexcept
    {
        size_t seed = 0;
        Amaranth::Mathematics::HashCombine(seed, matrix[0]);
        Amaranth::Mathematics::HashCombine(seed, matrix[1]);
        Amaranth::Mathematics::HashCombine(seed, matrix[2]);
        Amaranth::Mathematics::HashCombine(seed, matrix[3]);
        return seed;
    }
}; // namespace std
