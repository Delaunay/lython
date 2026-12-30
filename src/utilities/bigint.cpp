#include "utilities/bigint.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace lython {

BigInt::BigInt(int64_t value) {
    uint64_t m = value < 0 ? uint64_t(0) - uint64_t(value) : uint64_t(value);
    neg        = value < 0;
    while (m != 0) {
        mag.push_back(uint32_t(m));
        m >>= 32;
    }
}

BigInt BigInt::from_uint64(uint64_t value) {
    BigInt out;
    while (value != 0) {
        out.mag.push_back(uint32_t(value));
        value >>= 32;
    }
    return out;
}

BigInt BigInt::make(bool negative, Limbs limbs) {
    BigInt out;
    out.neg = negative;
    out.mag = std::move(limbs);
    out.normalize();
    return out;
}

void BigInt::normalize() {
    while (!mag.empty() && mag.back() == 0) {
        mag.pop_back();
    }
    if (mag.empty()) {
        neg = false;
    }
}

// Conversions
// -----------

static int digit_value(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    return 99;
}

bool BigInt::parse(std::string_view digits, int base, BigInt& out) {
    out = BigInt();
    if (digits.empty() || base < 2 || base > 36) {
        return false;
    }

    // accumulate chunks of digits that fit in a limb: mag = mag * base^k + chunk
    uint32_t    chunk      = 0;
    uint64_t    multiplier = 1;
    Limbs&      mag        = out.mag;
    auto        flush      = [&]() {
        uint64_t carry = chunk;
        for (uint32_t& limb: mag) {
            uint64_t v = uint64_t(limb) * multiplier + carry;
            limb       = uint32_t(v);
            carry      = v >> 32;
        }
        if (carry != 0) {
            mag.push_back(uint32_t(carry));
        }
        chunk      = 0;
        multiplier = 1;
    };

    for (char c: digits) {
        int d = digit_value(c);
        if (d >= base) {
            out = BigInt();
            return false;
        }
        if (multiplier * uint64_t(base) > 0xFFFFFFFFull) {
            flush();
        }
        chunk      = chunk * uint32_t(base) + uint32_t(d);
        multiplier = multiplier * uint64_t(base);
    }
    flush();
    out.normalize();
    return true;
}

std::string BigInt::to_string(int base) const {
    if (base < 2 || base > 36) {
        base = 10;
    }
    if (is_zero()) {
        return "0";
    }

    static const char* digits = "0123456789abcdefghijklmnopqrstuvwxyz";

    // largest power of base that fits in a limb
    uint32_t chunk_div   = uint32_t(base);
    int      chunk_count = 1;
    while (uint64_t(chunk_div) * uint64_t(base) <= 0xFFFFFFFFull) {
        chunk_div *= uint32_t(base);
        chunk_count += 1;
    }

    std::string out;
    Limbs       work = mag;
    while (!work.empty()) {
        uint32_t rem = divmod_small(work, chunk_div);
        // every chunk but the most significant one is zero padded
        for (int i = 0; i < chunk_count; i++) {
            if (work.empty() && rem == 0) {
                break;
            }
            out.push_back(digits[rem % uint32_t(base)]);
            rem /= uint32_t(base);
        }
    }
    if (neg) {
        out.push_back('-');
    }
    std::reverse(out.begin(), out.end());
    return out;
}

bool BigInt::fits_int64() const {
    if (mag.size() > 2) {
        return false;
    }
    uint64_t m = 0;
    for (std::size_t i = mag.size(); i > 0; i--) {
        m = (m << 32) | mag[i - 1];
    }
    if (neg) {
        return m <= uint64_t(1) << 63;
    }
    return m <= uint64_t(std::numeric_limits<int64_t>::max());
}

int64_t BigInt::to_int64() const {
    uint64_t m = 0;
    for (std::size_t i = std::min<std::size_t>(mag.size(), 2); i > 0; i--) {
        m = (m << 32) | mag[i - 1];
    }
    return neg ? int64_t(uint64_t(0) - m) : int64_t(m);
}

uint64_t BigInt::bit_length() const {
    if (mag.empty()) {
        return 0;
    }
    uint32_t top  = mag.back();
    uint64_t bits = uint64_t(mag.size() - 1) * 32;
    while (top != 0) {
        bits += 1;
        top >>= 1;
    }
    return bits;
}

// bit `i` of the magnitude
static bool test_bit(std::vector<uint32_t> const& mag, uint64_t i) {
    std::size_t limb = std::size_t(i / 32);
    if (limb >= mag.size()) {
        return false;
    }
    return (mag[limb] >> (i % 32)) & 1;
}

double BigInt::to_double() const {
    uint64_t bits = bit_length();
    if (bits <= 64) {
        uint64_t m = 0;
        for (std::size_t i = mag.size(); i > 0; i--) {
            m = (m << 32) | mag[i - 1];
        }
        // a single rounding: correct
        double d = double(m);
        return neg ? -d : d;
    }

    // keep 53 bits, round half to even using the next bit and a sticky bit
    uint64_t shift    = bits - 53;
    uint64_t mantissa = 0;
    for (uint64_t i = 0; i < 53; i++) {
        if (test_bit(mag, shift + i)) {
            mantissa |= uint64_t(1) << i;
        }
    }
    bool round_bit = test_bit(mag, shift - 1);
    bool sticky    = false;
    for (uint64_t i = 0; i + 1 < shift && !sticky; i++) {
        sticky = test_bit(mag, i);
    }
    if (round_bit && (sticky || (mantissa & 1))) {
        mantissa += 1;
    }

    double d = std::ldexp(double(mantissa), int(std::min<uint64_t>(shift, 4096)));
    return neg ? -d : d;
}

// python's numeric hash: the value modulo 2^61 - 1 with its sign, -1 is -2
uint64_t BigInt::hash() const {
    constexpr uint64_t modulus = (uint64_t(1) << 61) - 1;
    // r = (r * 2^32 + mag[i]) mod (2^61 - 1) in 64 bits: 2^61 = 1 (mod 2^61 - 1), so the bits
    // of r * 2^32 above the 61th fold back onto the low ones
    uint64_t r = 0;
    for (std::size_t i = mag.size(); i-- > 0;) {
        uint64_t t = ((r & ((uint64_t(1) << 29) - 1)) << 32) + (r >> 29) + uint64_t(mag[i]);
        t          = (t & modulus) + (t >> 61);
        r          = t >= modulus ? t - modulus : t;
    }
    int64_t h = neg ? -int64_t(r) : int64_t(r);
    return uint64_t(h == -1 ? -2 : h);
}

BigInt BigInt::from_double_exact(double value) {
    // only used for values that are integers (any double above 2^53 is)
    if (!std::isfinite(value)) {
        return BigInt();
    }
    double truncated = std::trunc(value);
    bool   negative  = truncated < 0;
    truncated        = std::fabs(truncated);

    int    exponent = 0;
    double fraction = std::frexp(truncated, &exponent);  // truncated = fraction * 2^exponent
    if (exponent <= 0) {
        return BigInt();
    }
    // 53 significant bits
    uint64_t mantissa = uint64_t(std::ldexp(fraction, 53));
    BigInt   out      = BigInt::from_uint64(mantissa);
    if (exponent >= 53) {
        out = out.shl(uint64_t(exponent - 53));
    } else {
        out = out.shr(uint64_t(53 - exponent));
    }
    return negative ? -out : out;
}

// Comparisons
// -----------

int BigInt::compare_mag(Limbs const& a, Limbs const& b) {
    if (a.size() != b.size()) {
        return a.size() < b.size() ? -1 : 1;
    }
    for (std::size_t i = a.size(); i > 0; i--) {
        if (a[i - 1] != b[i - 1]) {
            return a[i - 1] < b[i - 1] ? -1 : 1;
        }
    }
    return 0;
}

int BigInt::compare(BigInt const& other) const {
    if (neg != other.neg) {
        return neg ? -1 : 1;
    }
    int c = compare_mag(mag, other.mag);
    return neg ? -c : c;
}

// Arithmetic
// ----------

BigInt::Limbs BigInt::add_mag(Limbs const& a, Limbs const& b) {
    Limbs const& big   = a.size() >= b.size() ? a : b;
    Limbs const& small = a.size() >= b.size() ? b : a;

    Limbs    out(big.size() + 1, 0);
    uint64_t carry = 0;
    for (std::size_t i = 0; i < big.size(); i++) {
        uint64_t v = uint64_t(big[i]) + (i < small.size() ? small[i] : 0) + carry;
        out[i]     = uint32_t(v);
        carry      = v >> 32;
    }
    out[big.size()] = uint32_t(carry);
    return out;
}

BigInt::Limbs BigInt::sub_mag(Limbs const& a, Limbs const& b) {
    Limbs   out(a.size(), 0);
    int64_t borrow = 0;
    for (std::size_t i = 0; i < a.size(); i++) {
        int64_t v = int64_t(a[i]) - (i < b.size() ? int64_t(b[i]) : 0) - borrow;
        borrow    = v < 0 ? 1 : 0;
        out[i]    = uint32_t(v + (borrow << 32));
    }
    return out;
}

BigInt::Limbs BigInt::mul_mag(Limbs const& a, Limbs const& b) {
    if (a.empty() || b.empty()) {
        return Limbs();
    }
    Limbs out(a.size() + b.size(), 0);
    for (std::size_t i = 0; i < a.size(); i++) {
        uint64_t carry = 0;
        for (std::size_t j = 0; j < b.size(); j++) {
            uint64_t v = uint64_t(a[i]) * uint64_t(b[j]) + out[i + j] + carry;
            out[i + j] = uint32_t(v);
            carry      = v >> 32;
        }
        std::size_t k = i + b.size();
        while (carry != 0) {
            uint64_t v = uint64_t(out[k]) + carry;
            out[k]     = uint32_t(v);
            carry      = v >> 32;
            k += 1;
        }
    }
    return out;
}

uint32_t BigInt::divmod_small(Limbs& a, uint32_t divisor) {
    uint64_t rem = 0;
    for (std::size_t i = a.size(); i > 0; i--) {
        uint64_t cur = (rem << 32) | a[i - 1];
        a[i - 1]     = uint32_t(cur / divisor);
        rem          = cur % divisor;
    }
    while (!a.empty() && a.back() == 0) {
        a.pop_back();
    }
    return uint32_t(rem);
}

// Knuth, The Art of Computer Programming vol 2, 4.3.1 algorithm D
void BigInt::divmod_mag(Limbs const& a, Limbs const& b, Limbs& q, Limbs& r) {
    if (compare_mag(a, b) < 0) {
        q.clear();
        r = a;
        return;
    }

    if (b.size() == 1) {
        q             = a;
        uint32_t rem  = divmod_small(q, b[0]);
        r.clear();
        if (rem != 0) {
            r.push_back(rem);
        }
        return;
    }

    // normalize so the top limb of the divisor has its high bit set
    int shift = 0;
    for (uint32_t top = b.back(); (top & 0x80000000u) == 0; top <<= 1) {
        shift += 1;
    }

    auto shift_left = [](Limbs const& x, int s, std::size_t extra) {
        Limbs out(x.size() + extra, 0);
        for (std::size_t i = 0; i < x.size(); i++) {
            uint64_t v = uint64_t(x[i]) << s;
            out[i] |= uint32_t(v);
            if (i + 1 < out.size()) {
                out[i + 1] |= uint32_t(v >> 32);
            }
        }
        return out;
    };

    Limbs       v = shift_left(b, shift, 0);
    Limbs       u = shift_left(a, shift, 1);
    std::size_t n = v.size();
    std::size_t m = a.size() - n;

    q.assign(m + 1, 0);
    uint64_t const base = uint64_t(1) << 32;

    for (std::size_t jj = m + 1; jj > 0; jj--) {
        std::size_t j = jj - 1;

        uint64_t num  = (uint64_t(u[j + n]) << 32) | u[j + n - 1];
        uint64_t qhat = num / v[n - 1];
        uint64_t rhat = num % v[n - 1];

        while (qhat >= base || qhat * v[n - 2] > ((rhat << 32) | u[j + n - 2])) {
            qhat -= 1;
            rhat += v[n - 1];
            if (rhat >= base) {
                break;
            }
        }

        // u[j .. j+n] -= qhat * v
        int64_t  borrow = 0;
        uint64_t carry  = 0;
        for (std::size_t i = 0; i < n; i++) {
            uint64_t p = qhat * v[i] + carry;
            carry      = p >> 32;
            int64_t t  = int64_t(u[i + j]) - borrow - int64_t(uint32_t(p));
            borrow     = t < 0 ? 1 : 0;
            u[i + j]   = uint32_t(t);
        }
        int64_t t = int64_t(u[j + n]) - borrow - int64_t(carry);
        u[j + n]  = uint32_t(t);

        if (t < 0) {
            // qhat was one too large, add v back
            qhat -= 1;
            uint64_t c = 0;
            for (std::size_t i = 0; i < n; i++) {
                uint64_t s = uint64_t(u[i + j]) + v[i] + c;
                u[i + j]   = uint32_t(s);
                c          = s >> 32;
            }
            u[j + n] = uint32_t(uint64_t(u[j + n]) + c);
        }
        q[j] = uint32_t(qhat);
    }

    // remainder = u >> shift
    r.assign(n, 0);
    for (std::size_t i = 0; i < n; i++) {
        uint64_t lo = u[i] >> shift;
        uint64_t hi = (shift == 0) ? 0 : (uint64_t(u[i + 1]) << (32 - shift));
        r[i]        = uint32_t(lo | hi);
    }

    while (!q.empty() && q.back() == 0) {
        q.pop_back();
    }
    while (!r.empty() && r.back() == 0) {
        r.pop_back();
    }
}

BigInt BigInt::operator-() const {
    BigInt out = *this;
    if (!out.is_zero()) {
        out.neg = !out.neg;
    }
    return out;
}

BigInt BigInt::abs() const {
    BigInt out = *this;
    out.neg    = false;
    return out;
}

BigInt operator+(BigInt const& a, BigInt const& b) {
    if (a.neg == b.neg) {
        return BigInt::make(a.neg, BigInt::add_mag(a.mag, b.mag));
    }
    int c = BigInt::compare_mag(a.mag, b.mag);
    if (c == 0) {
        return BigInt();
    }
    if (c > 0) {
        return BigInt::make(a.neg, BigInt::sub_mag(a.mag, b.mag));
    }
    return BigInt::make(b.neg, BigInt::sub_mag(b.mag, a.mag));
}

BigInt operator-(BigInt const& a, BigInt const& b) { return a + (-b); }

BigInt operator*(BigInt const& a, BigInt const& b) {
    return BigInt::make(a.neg != b.neg, BigInt::mul_mag(a.mag, b.mag));
}

bool BigInt::divmod(BigInt const& a, BigInt const& b, BigInt& quotient, BigInt& remainder) {
    if (b.is_zero()) {
        return false;
    }
    Limbs q, r;
    divmod_mag(a.mag, b.mag, q, r);

    // truncated division
    BigInt tq = make(a.neg != b.neg, std::move(q));
    BigInt tr = make(a.neg, std::move(r));

    // floor: the remainder takes the sign of the divisor
    if (!tr.is_zero() && tr.neg != b.neg) {
        tq = tq - BigInt(1);
        tr = tr + b;
    }
    quotient  = std::move(tq);
    remainder = std::move(tr);
    return true;
}

BigInt BigInt::pow(uint64_t exponent) const {
    BigInt result(1);
    BigInt base = *this;
    while (exponent > 0) {
        if (exponent & 1) {
            result = result * base;
        }
        exponent >>= 1;
        if (exponent > 0) {
            base = base * base;
        }
    }
    return result;
}

BigInt BigInt::shl(uint64_t count) const {
    if (is_zero()) {
        return BigInt();
    }
    std::size_t limbs = std::size_t(count / 32);
    int         bits  = int(count % 32);

    Limbs out(limbs + mag.size() + 1, 0);
    for (std::size_t i = 0; i < mag.size(); i++) {
        uint64_t v = uint64_t(mag[i]) << bits;
        out[i + limbs] |= uint32_t(v);
        out[i + limbs + 1] |= uint32_t(v >> 32);
    }
    return make(neg, std::move(out));
}

BigInt BigInt::shr(uint64_t count) const {
    if (neg) {
        // floor(a / 2^n) == -((|a| - 1) >> n) - 1
        BigInt m = abs() - BigInt(1);
        return -(m.shr(count)) - BigInt(1);
    }
    std::size_t limbs = std::size_t(count / 32);
    if (limbs >= mag.size()) {
        return BigInt();
    }
    int   bits = int(count % 32);
    Limbs out(mag.size() - limbs, 0);
    for (std::size_t i = 0; i < out.size(); i++) {
        uint64_t lo = mag[i + limbs] >> bits;
        uint64_t hi = 0;
        if (bits != 0 && i + limbs + 1 < mag.size()) {
            hi = uint64_t(mag[i + limbs + 1]) << (32 - bits);
        }
        out[i] = uint32_t(lo | hi);
    }
    return make(false, std::move(out));
}

// Bitwise
// -------

BigInt::Limbs BigInt::to_twos(std::size_t size) const {
    Limbs out(size, 0);
    for (std::size_t i = 0; i < mag.size() && i < size; i++) {
        out[i] = mag[i];
    }
    if (neg) {
        // invert and add one
        uint64_t carry = 1;
        for (uint32_t& limb: out) {
            uint64_t v = uint64_t(uint32_t(~limb)) + carry;
            limb       = uint32_t(v);
            carry      = v >> 32;
        }
    }
    return out;
}

BigInt BigInt::from_twos(Limbs const& limbs) {
    bool negative = !limbs.empty() && (limbs.back() & 0x80000000u);
    if (!negative) {
        return make(false, limbs);
    }
    Limbs    out   = limbs;
    uint64_t carry = 1;
    for (uint32_t& limb: out) {
        uint64_t v = uint64_t(uint32_t(~limb)) + carry;
        limb       = uint32_t(v);
        carry      = v >> 32;
    }
    return make(true, std::move(out));
}

BigInt operator&(BigInt const& a, BigInt const& b) {
    std::size_t   size = std::max(a.mag.size(), b.mag.size()) + 1;
    BigInt::Limbs x    = a.to_twos(size);
    BigInt::Limbs y    = b.to_twos(size);
    for (std::size_t i = 0; i < size; i++) {
        x[i] &= y[i];
    }
    return BigInt::from_twos(x);
}

BigInt operator|(BigInt const& a, BigInt const& b) {
    std::size_t size = std::max(a.mag.size(), b.mag.size()) + 1;
    BigInt::Limbs x  = a.to_twos(size);
    BigInt::Limbs y  = b.to_twos(size);
    for (std::size_t i = 0; i < size; i++) {
        x[i] |= y[i];
    }
    return BigInt::from_twos(x);
}

BigInt operator^(BigInt const& a, BigInt const& b) {
    std::size_t size = std::max(a.mag.size(), b.mag.size()) + 1;
    BigInt::Limbs x  = a.to_twos(size);
    BigInt::Limbs y  = b.to_twos(size);
    for (std::size_t i = 0; i < size; i++) {
        x[i] ^= y[i];
    }
    return BigInt::from_twos(x);
}

BigInt BigInt::operator~() const {
    // ~x == -x - 1
    return -(*this) - BigInt(1);
}

std::ostream& operator<<(std::ostream& out, BigInt const& value) { return out << value.to_string(10); }

}  // namespace lython
