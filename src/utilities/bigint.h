#pragma once

#include <cstddef>
#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace lython {

// Arbitrary precision signed integer (python's int semantics)
//
// Sign + magnitude, the magnitude is little endian base 2^32 without leading zeros.
// Zero has an empty magnitude and is never negative.
//
// Used for integer literals that do not fit in 64 bits and by the register VM
// when an integer operation overflows int64.
class BigInt {
    public:
    BigInt() = default;
    BigInt(int64_t value);

    static BigInt from_uint64(uint64_t value);

    // integral part of a finite double (0 for inf / nan)
    static BigInt from_double_exact(double value);

    // `digits` has no sign, no prefix and no `_` separators; base in [2, 36].
    // Returns false if a character is not a valid digit or if digits is empty
    static bool parse(std::string_view digits, int base, BigInt& out);

    // base in [2, 36], lower case digits, `-` prefix for negative numbers, no base prefix
    std::string to_string(int base = 10) const;

    bool is_zero() const { return mag.empty(); }
    bool negative() const { return neg; }
    int  sign() const { return is_zero() ? 0 : (neg ? -1 : 1); }

    bool    fits_int64() const;
    int64_t to_int64() const;  // only valid if fits_int64()

    // correctly rounded (half to even), +/-inf when out of range
    double to_double() const;

    // number of bits of the magnitude (python's int.bit_length())
    uint64_t bit_length() const;
    // number of 32 bit limbs of the magnitude: the size of the value a native converts
    // (BigInt::to_string) or shifts, so that it can charge its work before it does it
    std::size_t limb_count() const { return mag.size(); }

    // equal values hash the same as the equal double when the double is exact
    uint64_t hash() const;

    int compare(BigInt const& other) const;

    bool operator==(BigInt const& other) const { return neg == other.neg && mag == other.mag; }
    bool operator!=(BigInt const& other) const { return !(*this == other); }
    bool operator<(BigInt const& other) const { return compare(other) < 0; }

    BigInt operator-() const;
    BigInt abs() const;

    friend BigInt operator+(BigInt const& a, BigInt const& b);
    friend BigInt operator-(BigInt const& a, BigInt const& b);
    friend BigInt operator*(BigInt const& a, BigInt const& b);

    // floor division / modulo (python semantics), returns false when b == 0
    static bool divmod(BigInt const& a, BigInt const& b, BigInt& quotient, BigInt& remainder);

    BigInt pow(uint64_t exponent) const;

    // arithmetic shifts, shr rounds toward negative infinity like python
    BigInt shl(uint64_t count) const;
    BigInt shr(uint64_t count) const;

    // two's complement semantics with an infinite sign extension (python)
    friend BigInt operator&(BigInt const& a, BigInt const& b);
    friend BigInt operator|(BigInt const& a, BigInt const& b);
    friend BigInt operator^(BigInt const& a, BigInt const& b);
    BigInt        operator~() const;

    private:
    using Limbs = std::vector<uint32_t>;

    bool  neg = false;
    Limbs mag;

    void normalize();

    static int   compare_mag(Limbs const& a, Limbs const& b);
    static Limbs add_mag(Limbs const& a, Limbs const& b);
    static Limbs sub_mag(Limbs const& a, Limbs const& b);  // requires |a| >= |b|
    static Limbs mul_mag(Limbs const& a, Limbs const& b);
    static void  divmod_mag(Limbs const& a, Limbs const& b, Limbs& q, Limbs& r);
    static uint32_t divmod_small(Limbs& a, uint32_t divisor);  // in place, returns remainder

    // two's complement helpers for the bitwise operators
    Limbs         to_twos(std::size_t size) const;
    static BigInt from_twos(Limbs const& limbs);

    static BigInt make(bool negative, Limbs limbs);
};

std::ostream& operator<<(std::ostream& out, BigInt const& value);

}  // namespace lython
