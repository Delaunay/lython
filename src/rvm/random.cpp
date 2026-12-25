//
// _random: the Mersenne Twister of CPython's _randommodule.c (the same sequences for the same
// seeds), os.urandom and sha512 (random.seed of a str / bytes, like CPython)
//
// A generator's state is a bytes object owned by its random.Random instance (the python side,
// src/rvm/lib/random.py): no global state, every VM and every Random has its own.
//

#include "rvm/object.h"
#include "rvm/vm.h"

#include <cstring>
#include <fstream>
#include <random>

namespace lython {
namespace rvm {

namespace {

constexpr int      N          = 624;
constexpr int      M          = 397;
constexpr uint32_t MATRIX_A   = 0x9908b0dfU;
constexpr uint32_t UPPER_MASK = 0x80000000U;
constexpr uint32_t LOWER_MASK = 0x7fffffffU;

struct MTState {
    uint32_t mt[N];
    int32_t  index;
};

constexpr std::size_t STATE_SIZE = sizeof(MTState);

MTState* mt_state(VM& vm, TValue v) {
    if (!v.is<Bytes>() || v.as<Bytes>()->data.size() != STATE_SIZE) {
        vm.raise(vm.b.TypeError, "invalid random state");
    }
    return reinterpret_cast<MTState*>(&v.as<Bytes>()->data[0]);
}

uint32_t genrand_uint32(MTState* self) {
    static const uint32_t mag01[2] = {0x0U, MATRIX_A};
    uint32_t*             mt       = self->mt;
    uint32_t              y;

    if (self->index >= N) {
        int kk;
        for (kk = 0; kk < N - M; kk++) {
            y      = (mt[kk] & UPPER_MASK) | (mt[kk + 1] & LOWER_MASK);
            mt[kk] = mt[kk + M] ^ (y >> 1) ^ mag01[y & 0x1U];
        }
        for (; kk < N - 1; kk++) {
            y      = (mt[kk] & UPPER_MASK) | (mt[kk + 1] & LOWER_MASK);
            mt[kk] = mt[kk + (M - N)] ^ (y >> 1) ^ mag01[y & 0x1U];
        }
        y         = (mt[N - 1] & UPPER_MASK) | (mt[0] & LOWER_MASK);
        mt[N - 1] = mt[M - 1] ^ (y >> 1) ^ mag01[y & 0x1U];
        self->index = 0;
    }

    y = mt[self->index++];
    y ^= (y >> 11);
    y ^= (y << 7) & 0x9d2c5680U;
    y ^= (y << 15) & 0xefc60000U;
    y ^= (y >> 18);
    return y;
}

void init_genrand(MTState* self, uint32_t s) {
    uint32_t* mt = self->mt;
    mt[0]        = s;
    for (int mti = 1; mti < N; mti++) {
        mt[mti] = (1812433253U * (mt[mti - 1] ^ (mt[mti - 1] >> 30)) + uint32_t(mti));
    }
    self->index = N;
}

void init_by_array(MTState* self, std::vector<uint32_t> const& key) {
    init_genrand(self, 19650218U);
    uint32_t*   mt         = self->mt;
    std::size_t key_length = key.size();
    std::size_t i = 1, j = 0;
    std::size_t k = (N > key_length ? N : key_length);
    for (; k; k--) {
        mt[i] = (mt[i] ^ ((mt[i - 1] ^ (mt[i - 1] >> 30)) * 1664525U)) + key[j] + uint32_t(j);
        i++;
        j++;
        if (i >= N) {
            mt[0] = mt[N - 1];
            i     = 1;
        }
        if (j >= key_length) {
            j = 0;
        }
    }
    for (k = N - 1; k; k--) {
        mt[i] = (mt[i] ^ ((mt[i - 1] ^ (mt[i - 1] >> 30)) * 1566083941U)) - uint32_t(i);
        i++;
        if (i >= N) {
            mt[0] = mt[N - 1];
            i     = 1;
        }
    }
    mt[0] = 0x80000000U;
}

std::string urandom_bytes(std::size_t n) {
    std::string   out(n, '\0');
    std::ifstream dev("/dev/urandom", std::ios::binary);
    if (dev && dev.read(&out[0], std::streamsize(n))) {
        return out;
    }
    std::random_device rd;
    for (std::size_t i = 0; i < n; i++) {
        out[i] = char(rd() & 0xFF);
    }
    return out;
}

BigInt int_value(TValue v) { return v.is<Long>() ? v.as<Long>()->value : BigInt(v.as_int()); }

bool is_int(VM& vm, TValue v) {
    v = vm.plain(v);
    return v.is_integral() || v.is<Long>();
}

// _random.new_state(): a state seeded with init_genrand(19650218) (seeded again by Random)
TValue random_new_state(VM& vm, TValue, CallArgs const&) {
    std::string data(STATE_SIZE, '\0');
    init_genrand(reinterpret_cast<MTState*>(&data[0]), 19650218U);
    return vm.new_bytes(std::move(data));
}

// _random.seed(state, n): n an int (its absolute value), None (urandom) or another hashable
// (its hash)
TValue random_seed(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "seed() takes 2 arguments");
    }
    TValue                n = vm.plain(args[1]);
    std::vector<uint32_t> key;
    if (n.is_none()) {
        vm.require(Capability::Random, "seeding from the system randomness");
        std::string bytes = urandom_bytes(N * 4);
        key.resize(N);
        std::memcpy(key.data(), bytes.data(), N * 4);
    } else {
        // a hash is used as a size_t, like CPython
        BigInt value = is_int(vm, n) ? int_value(n).abs() : BigInt::from_uint64(uint64_t(vm.hash(n)));
        BigInt mask(int64_t(0xFFFFFFFF));
        while (!value.is_zero()) {
            key.push_back(uint32_t((value & mask).to_int64()));
            value = value.shr(32);
        }
        if (key.empty()) {
            key.push_back(0);
        }
    }
    init_by_array(mt_state(vm, args[0]), key);
    return TValue::none();
}

// _random.random(state): a float in [0, 1) from 53 random bits
TValue random_random(VM& vm, TValue, CallArgs const& args) {
    MTState* self = mt_state(vm, args.npos > 0 ? args[0] : TValue::none());
    uint32_t a    = genrand_uint32(self) >> 5;
    uint32_t b    = genrand_uint32(self) >> 6;
    return TValue::number((a * 67108864.0 + b) * (1.0 / 9007199254740992.0));
}

// _random.getrandbits(state, k): an int of k random bits
TValue random_getrandbits(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "getrandbits() takes 2 arguments");
    }
    MTState* self = mt_state(vm, args[0]);
    TValue   kv   = vm.plain(args[1]);
    if (!kv.is_integral()) {
        if (kv.is<Long>()) {
            vm.raise(vm.b.OverflowError, "Python int too large to convert to C int");
        }
        vm.raise(vm.b.TypeError, "'" + vm.type_name(kv) + "' object cannot be interpreted as an integer");
    }
    int64_t k = kv.as_int();
    if (k < 0) {
        vm.raise(vm.b.ValueError, "number of bits must be non-negative");
    }
    if (k == 0) {
        return TValue::integer(0);
    }
    if (k <= 32) {
        return TValue::integer(int64_t(genrand_uint32(self) >> (32 - k)));
    }
    if (k <= 63) {
        uint64_t low  = genrand_uint32(self);
        uint64_t high = genrand_uint32(self) >> (64 - k);
        return TValue::integer(int64_t((high << 32) | low));
    }
    // little endian words, the last one keeps its high bits
    BigInt   result;
    uint64_t shift = 0;
    for (; k > 0; k -= 32, shift += 32) {
        uint32_t r = genrand_uint32(self);
        if (k < 32) {
            r >>= (32 - k);
        }
        result = result | BigInt(int64_t(r)).shl(shift);
    }
    return vm.make_int(result);
}

// _random.getstate(state): the 624 words and the index
TValue random_getstate(VM& vm, TValue, CallArgs const& args) {
    MTState*            self = mt_state(vm, args.npos > 0 ? args[0] : TValue::none());
    std::vector<TValue> items;
    items.reserve(N + 1);
    for (int i = 0; i < N; i++) {
        items.push_back(TValue::integer(int64_t(self->mt[i])));
    }
    items.push_back(TValue::integer(self->index));
    return TValue::object(vm.new_tuple(std::move(items)));
}

// _random.setstate(state, words)
TValue random_setstate(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "setstate() takes 2 arguments");
    }
    MTState* self = mt_state(vm, args[0]);
    if (!args[1].is<Tuple>()) {
        vm.raise(vm.b.TypeError, "state vector must be a tuple");
    }
    std::vector<TValue> const& items = args[1].as<Tuple>()->items;
    if (items.size() != N + 1) {
        vm.raise(vm.b.ValueError, "state vector is the wrong size");
    }
    MTState state;
    for (int i = 0; i < N + 1; i++) {
        TValue v = vm.plain(items[i]);
        if (!v.is_integral() || v.as_int() < 0 || v.as_int() > 0xFFFFFFFFLL) {
            if (i < N && (v.is_integral() || v.is<Long>())) {
                vm.raise(vm.b.OverflowError, "Python int too large to convert to C unsigned long");
            }
            if (i == N && v.is_integral()) {
                vm.raise(vm.b.ValueError, "invalid state");
            }
            vm.raise(vm.b.TypeError, "state vector items must be integers");
        }
        if (i < N) {
            state.mt[i] = uint32_t(v.as_int());
        } else {
            if (v.as_int() > N) {
                vm.raise(vm.b.ValueError, "invalid state");
            }
            state.index = int32_t(v.as_int());
        }
    }
    *self = state;
    return TValue::none();
}

// _random.urandom(n): n random bytes from the system (os.urandom)
TValue random_urandom(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 1 || !vm.plain(args[0]).is_integral()) {
        vm.raise(vm.b.TypeError, "urandom() takes an int");
    }
    int64_t n = vm.plain(args[0]).as_int();
    if (n < 0) {
        vm.raise(vm.b.ValueError, "negative argument not allowed");
    }
    vm.require(Capability::Random, "os.urandom()");
    return vm.new_bytes(urandom_bytes(std::size_t(n)));
}

// SHA-512 (FIPS 180-4)
struct Sha512 {
    static constexpr uint64_t K[80] = {
        0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
        0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
        0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
        0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
        0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
        0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
        0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
        0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
        0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
        0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

    static uint64_t rotr(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

    static std::string digest(std::string const& message) {
        uint64_t h[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
                         0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
                         0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
        std::string data = message;
        uint64_t    bits = uint64_t(message.size()) * 8;
        data += char(0x80);
        while (data.size() % 128 != 112) {
            data += char(0);
        }
        data.append(8, char(0));  // the high 64 bits of the 128 bits length
        for (int i = 7; i >= 0; i--) {
            data += char((bits >> (i * 8)) & 0xFF);
        }
        for (std::size_t chunk = 0; chunk < data.size(); chunk += 128) {
            uint64_t w[80];
            for (int i = 0; i < 16; i++) {
                w[i] = 0;
                for (int b = 0; b < 8; b++) {
                    w[i] = (w[i] << 8) | uint8_t(data[chunk + i * 8 + b]);
                }
            }
            for (int i = 16; i < 80; i++) {
                uint64_t s0 = rotr(w[i - 15], 1) ^ rotr(w[i - 15], 8) ^ (w[i - 15] >> 7);
                uint64_t s1 = rotr(w[i - 2], 19) ^ rotr(w[i - 2], 61) ^ (w[i - 2] >> 6);
                w[i]        = w[i - 16] + s0 + w[i - 7] + s1;
            }
            uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int i = 0; i < 80; i++) {
                uint64_t S1    = rotr(e, 14) ^ rotr(e, 18) ^ rotr(e, 41);
                uint64_t ch    = (e & f) ^ (~e & g);
                uint64_t temp1 = hh + S1 + ch + K[i] + w[i];
                uint64_t S0    = rotr(a, 28) ^ rotr(a, 34) ^ rotr(a, 39);
                uint64_t maj   = (a & b) ^ (a & c) ^ (b & c);
                uint64_t temp2 = S0 + maj;
                hh             = g;
                g              = f;
                f              = e;
                e              = d + temp1;
                d              = c;
                c              = b;
                b              = a;
                a              = temp1 + temp2;
            }
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
            h[4] += e;
            h[5] += f;
            h[6] += g;
            h[7] += hh;
        }
        std::string out;
        for (uint64_t v: h) {
            for (int i = 7; i >= 0; i--) {
                out += char((v >> (i * 8)) & 0xFF);
            }
        }
        return out;
    }
};

// _random.sha512(data): the 64 bytes digest of a bytes-like object
TValue random_sha512(VM& vm, TValue, CallArgs const& args) {
    buffer::MemoryView view;
    if (args.npos != 1 || !vm.get_buffer(args[0], view)) {
        vm.raise(vm.b.TypeError, "sha512() takes a bytes-like object");
    }
    return vm.new_bytes(Sha512::digest(view.tobytes()));
}

}  // namespace

TValue module_random_native(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("_random");
    Pin     pin(vm, {TValue::object(mod)});
    auto    def = [&](const char* name, NativeFn fn) { vm.def(mod->globals, name, fn); };
    def("new_state", random_new_state);
    def("seed", random_seed);
    def("random", random_random);
    def("getrandbits", random_getrandbits);
    def("getstate", random_getstate);
    def("setstate", random_setstate);
    def("urandom", random_urandom);
    def("sha512", random_sha512);
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
