#pragma once

/**
 * Pseudorandom number generators and distributions.
 *
 * Similar overall design to <random> header, but not fully compatible
 *
 *     - using a generator from here with a std distribution works, the other
 *       way around does not
 *     - can call '.uniform()', '.normal()', and '.bernoulli()' directly on the
 *       generator, without explicitly creating a distribution object
 *     - distributions provide additional information about themselves, such as
 *       '.mean()', '.variance()', ...
 *     - slight biases in the distributions are acceptable for the sake of
 *       performance as long as no simulation of practical scale can detect it
 *     - distributions are not templated, real numbers are fixed as 'double'
 *           * just being able to switch between 'float' and 'double' does
 *             not seem overly useful (this would change if simd<float/double>
 *             were supported)
 *           * in more complicated situations, it is unclear (to me) whether
 *             we want to template the parameter type or the result type
 */

#include "fmt/format.h"

#include "util/hash.h"
#include "util/simd.h"
#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <random>
#include <tuple>

namespace util {

// return gaussian/normal random value using ziggurat method
template <class Rng> double ziggurat_normal(Rng &rng)
{
	// tables for the Ziggurat method
	auto pdf = [](double x) { return std::exp(-0.5 * x * x); };
	constexpr int n = 16; // must be power of two
	static constexpr double table_x[17] = {
	    0,
	    0.5760613949656382,
	    0.7848844962025341,
	    0.9423784527652854,
	    1.0773743224753307,
	    1.200704026435259,
	    1.3180610326087927,
	    1.4332000178637592,
	    1.5491474170121649,
	    1.6688615282467072,
	    1.7958043759924367,
	    1.9347422398932554,
	    2.093335394648163,
	    2.2862554378205204,
	    2.5498700041250193,
	    3.0419762337330707,
	    9,
	};
	static constexpr double table_y[17] = {
	    1,
	    0.8471111497389042,
	    0.734899270434089,
	    0.641440677341622,
	    0.5596925211819822,
	    0.4863410853434781,
	    0.41952068615317745,
	    0.35806843715908643,
	    0.3012156396855146,
	    0.24844112073029095,
	    0.1993971571819638,
	    0.15387514265202898,
	    0.11180192085428531,
	    0.0732789444190452,
	    0.03873860933779797,
	    0.00978592937289994,
	    2.576757109154981e-18,
	};

	// implementaion notes:
	//    * a uniform double does not (usually) use the low bits of the
	//      random 64-bit value. Therefore we can simply use some for
	//      randomly selecting the layer and the sign
	//    * only ~2^-64 of the pdf is outside of a 9-sigma radius. Therefore
	//      it will not be practically noticable if we just cut off there
	//    * implementation could be slightly optimized by pre-multiplying
	//      tablex by 2^-64 and such ideas
	//    * also, for maximal performance, one might use exponential tails
	//      instead of truncation, and also bigger tables

	while (true)
	{
		auto u = rng();
		auto i = (size_t)(u & (n - 1));
		auto x = u * 0x1.0p-64;
		x *= table_x[i + 1];
		if (x > table_x[i])
			if (table_y[i + 1] + rng.uniform() * (table_y[i] - table_y[i + 1]) >
			    pdf(x))
				continue;

		return (u & n) ? x : -x;
	}
}

// This is the 'splitmix64' generator by Sebastiano Vigna.
//   * Adapted from: xoroshiro.di.unimi.it/splitmix64.c (public domain)
//   * Summary: The tiny 64-bit state is necessarily insufficient for serious
//     applications. Though inside that limitation, the statistical quality is
//     surprisingly high.
class splitmix64
{
	uint64_t s = 0; // all values are allowed

  public:
	splitmix64() = default;
	explicit constexpr splitmix64(uint64_t x) noexcept : s(x) {}

	using result_type = uint64_t;
	static constexpr uint64_t min() noexcept { return 0; }
	static constexpr uint64_t max() noexcept { return UINT64_MAX; }

	constexpr void seed(uint64_t x) noexcept { s = x; }

	// generate next value in the random sequence
	constexpr uint64_t operator()() noexcept
	{
		s += 0x9e3779b97f4a7c15;
		uint64_t z = s;
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
		z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
		return z ^ (z >> 31);
	}
};

// Produce a random variate from the exponential distribution Exp(ln(2)/2^32),
// rounded to whole integers. Scale is chosen for (1) convenient implementation
// in pure integer arithmetic and (2) compromise between precision bits and
// ability to add together multiple samples. The latter is relevant if
// exponential variates are used as waiting times of a Poisson process.
template <class Rng> constexpr uint64_t exponential_integer(Rng &rng) noexcept
{
	// table[j] = round(-2^32 * log2(1 - j/512)), j = 0..255
	// NOTE: table[256] should logically store 2^32, which does not fit in
	// uint32_t. Thanks to modular arithmetic, we can equivalently store 0.
	constexpr uint32_t table[257] = {
	    UINT32_C(0),          UINT32_C(12114037),   UINT32_C(24251804),
	    UINT32_C(36413394),   UINT32_C(48598900),   UINT32_C(60808418),
	    UINT32_C(73042041),   UINT32_C(85299865),   UINT32_C(97581986),
	    UINT32_C(109888500),  UINT32_C(122219505),  UINT32_C(134575099),
	    UINT32_C(146955378),  UINT32_C(159360444),  UINT32_C(171790394),
	    UINT32_C(184245329),  UINT32_C(196725349),  UINT32_C(209230556),
	    UINT32_C(221761052),  UINT32_C(234316939),  UINT32_C(246898320),
	    UINT32_C(259505299),  UINT32_C(272137980),  UINT32_C(284796468),
	    UINT32_C(297480870),  UINT32_C(310191291),  UINT32_C(322927838),
	    UINT32_C(335690619),  UINT32_C(348479742),  UINT32_C(361295317),
	    UINT32_C(374137452),  UINT32_C(387006258),  UINT32_C(399901847),
	    UINT32_C(412824329),  UINT32_C(425773818),  UINT32_C(438750426),
	    UINT32_C(451754267),  UINT32_C(464785456),  UINT32_C(477844107),
	    UINT32_C(490930338),  UINT32_C(504044265),  UINT32_C(517186005),
	    UINT32_C(530355676),  UINT32_C(543553398),  UINT32_C(556779290),
	    UINT32_C(570033472),  UINT32_C(583316067),  UINT32_C(596627196),
	    UINT32_C(609966981),  UINT32_C(623335548),  UINT32_C(636733019),
	    UINT32_C(650159520),  UINT32_C(663615178),  UINT32_C(677100119),
	    UINT32_C(690614471),  UINT32_C(704158363),  UINT32_C(717731924),
	    UINT32_C(731335284),  UINT32_C(744968575),  UINT32_C(758631927),
	    UINT32_C(772325476),  UINT32_C(786049353),  UINT32_C(799803694),
	    UINT32_C(813588634),  UINT32_C(827404309),  UINT32_C(841250858),
	    UINT32_C(855128418),  UINT32_C(869037129),  UINT32_C(882977131),
	    UINT32_C(896948564),  UINT32_C(910951571),  UINT32_C(924986295),
	    UINT32_C(939052880),  UINT32_C(953151471),  UINT32_C(967282214),
	    UINT32_C(981445255),  UINT32_C(995640744),  UINT32_C(1009868828),
	    UINT32_C(1024129658), UINT32_C(1038423386), UINT32_C(1052750162),
	    UINT32_C(1067110141), UINT32_C(1081503476), UINT32_C(1095930323),
	    UINT32_C(1110390838), UINT32_C(1124885179), UINT32_C(1139413505),
	    UINT32_C(1153975975), UINT32_C(1168572750), UINT32_C(1183203991),
	    UINT32_C(1197869863), UINT32_C(1212570530), UINT32_C(1227306156),
	    UINT32_C(1242076909), UINT32_C(1256882957), UINT32_C(1271724469),
	    UINT32_C(1286601614), UINT32_C(1301514564), UINT32_C(1316463493),
	    UINT32_C(1331448574), UINT32_C(1346469983), UINT32_C(1361527896),
	    UINT32_C(1376622490), UINT32_C(1391753946), UINT32_C(1406922443),
	    UINT32_C(1422128164), UINT32_C(1437371291), UINT32_C(1452652009),
	    UINT32_C(1467970504), UINT32_C(1483326963), UINT32_C(1498721574),
	    UINT32_C(1514154529), UINT32_C(1529626018), UINT32_C(1545136233),
	    UINT32_C(1560685371), UINT32_C(1576273626), UINT32_C(1591901195),
	    UINT32_C(1607568278), UINT32_C(1623275075), UINT32_C(1639021787),
	    UINT32_C(1654808619), UINT32_C(1670635775), UINT32_C(1686503461),
	    UINT32_C(1702411885), UINT32_C(1718361258), UINT32_C(1734351791),
	    UINT32_C(1750383697), UINT32_C(1766457189), UINT32_C(1782572486),
	    UINT32_C(1798729804), UINT32_C(1814929364), UINT32_C(1831171386),
	    UINT32_C(1847456095), UINT32_C(1863783714), UINT32_C(1880154472),
	    UINT32_C(1896568595), UINT32_C(1913026315), UINT32_C(1929527864),
	    UINT32_C(1946073476), UINT32_C(1962663387), UINT32_C(1979297835),
	    UINT32_C(1995977059), UINT32_C(2012701301), UINT32_C(2029470806),
	    UINT32_C(2046285817), UINT32_C(2063146584), UINT32_C(2080053356),
	    UINT32_C(2097006384), UINT32_C(2114005923), UINT32_C(2131052228),
	    UINT32_C(2148145558), UINT32_C(2165286172), UINT32_C(2182474333),
	    UINT32_C(2199710305), UINT32_C(2216994355), UINT32_C(2234326753),
	    UINT32_C(2251707768), UINT32_C(2269137676), UINT32_C(2286616751),
	    UINT32_C(2304145272), UINT32_C(2321723519), UINT32_C(2339351776),
	    UINT32_C(2357030327), UINT32_C(2374759461), UINT32_C(2392539467),
	    UINT32_C(2410370639), UINT32_C(2428253272), UINT32_C(2446187664),
	    UINT32_C(2464174115), UINT32_C(2482212928), UINT32_C(2500304410),
	    UINT32_C(2518448868), UINT32_C(2536646614), UINT32_C(2554897962),
	    UINT32_C(2573203228), UINT32_C(2591562731), UINT32_C(2609976796),
	    UINT32_C(2628445745), UINT32_C(2646969908), UINT32_C(2665549617),
	    UINT32_C(2684185204), UINT32_C(2702877007), UINT32_C(2721625366),
	    UINT32_C(2740430625), UINT32_C(2759293130), UINT32_C(2778213230),
	    UINT32_C(2797191278), UINT32_C(2816227631), UINT32_C(2835322648),
	    UINT32_C(2854476691), UINT32_C(2873690127), UINT32_C(2892963324),
	    UINT32_C(2912296657), UINT32_C(2931690501), UINT32_C(2951145236),
	    UINT32_C(2970661245), UINT32_C(2990238917), UINT32_C(3009878642),
	    UINT32_C(3029580815), UINT32_C(3049345833), UINT32_C(3069174100),
	    UINT32_C(3089066021), UINT32_C(3109022006), UINT32_C(3129042469),
	    UINT32_C(3149127829), UINT32_C(3169278507), UINT32_C(3189494929),
	    UINT32_C(3209777527), UINT32_C(3230126734), UINT32_C(3250542990),
	    UINT32_C(3271026737), UINT32_C(3291578425), UINT32_C(3312198504),
	    UINT32_C(3332887431), UINT32_C(3353645668), UINT32_C(3374473681),
	    UINT32_C(3395371941), UINT32_C(3416340922), UINT32_C(3437381105),
	    UINT32_C(3458492976), UINT32_C(3479677024), UINT32_C(3500933744),
	    UINT32_C(3522263638), UINT32_C(3543667210), UINT32_C(3565144972),
	    UINT32_C(3586697439), UINT32_C(3608325133), UINT32_C(3630028581),
	    UINT32_C(3651808315), UINT32_C(3673664874), UINT32_C(3695598801),
	    UINT32_C(3717610647), UINT32_C(3739700966), UINT32_C(3761870321),
	    UINT32_C(3784119279), UINT32_C(3806448413), UINT32_C(3828858303),
	    UINT32_C(3851349537), UINT32_C(3873922706), UINT32_C(3896578409),
	    UINT32_C(3919317253), UINT32_C(3942139850), UINT32_C(3965046819),
	    UINT32_C(3988038786), UINT32_C(4011116384), UINT32_C(4034280254),
	    UINT32_C(4057531043), UINT32_C(4080869406), UINT32_C(4104296005),
	    UINT32_C(4127811510), UINT32_C(4151416597), UINT32_C(4175111953),
	    UINT32_C(4198898271), UINT32_C(4222776250), UINT32_C(4246746601),
	    UINT32_C(4270810041), UINT32_C(0)};

	int k = std::countl_one(rng());
	uint64_t v = rng();
	auto j = static_cast<uint8_t>(v >> 56);
	auto s = static_cast<uint32_t>(v >> 24);

	// NOTE: subtraction in b must be modulo 2^32 for the trick at j=255.
	const uint32_t a = table[j];
	const uint32_t b = table[j + 1] - a;
	return (uint64_t(k) << 32) + a + ((uint64_t(b) * s) >> 32);
}

// This is the 'xoshiro256**' generator by David Blackman and Sebastiano Vigna.
//   * Adapted from  xoshiro.di.unimi.it/xoshiro256starstar.c (public domain)
//   * summary: good default RNG for all non-crypographic purposes: very fast,
//     passes all statistical tests, long enough period even for large-scale
//     parallel applications (assuming proper seeding of course).
//   * NOTE: the default constructor produces a reproducible, fixed sequence.
//     For actual unpredictableness, use something like:
//       std::random_device rd;
//       auto rng = util::xoshiro256(rd);     // good: full 256 bits of entropy
//       // auto rng = util::xoshiro256(rd()); // bad: only 32 bits of entropy
//   * TODO: implement a parallel SIMD varsion of this
class xoshiro256
{
	// proper random seed (https://xkcd.com/221/)
	uint64_t s[4] = {0x96e6894f9b65d344, 0x6daee646384208ad, 0x5a1d2bd4e398da13,
	                 0x500e2c89319b8469};

  public:
	// the default constructor produces a fixed pseudo-random sequence, not
	// equal to anything that is reached via the seeding functions
	constexpr xoshiro256() noexcept = default;

	// constructor with explicit seeds
	constexpr explicit xoshiro256(uint64_t x) noexcept { seed(x); }
	constexpr explicit xoshiro256(uint64_t x, uint64_t y) noexcept
	{
		seed(x, y);
	}
	explicit xoshiro256(std::string_view s) noexcept { seed(s); }

	// seed from random device (takes full 256 bits of entropy)
	explicit xoshiro256(std::random_device &rd) { seed(rd); }

	using result_type = uint64_t;
	static constexpr uint64_t min() { return 0; }
	static constexpr uint64_t max() { return UINT64_MAX; }

	// seed from a 64 bit integer
	constexpr void seed(uint64_t x) noexcept
	{
		splitmix64 gen(x);
		s[0] = gen();
		s[1] = gen();
		s[2] = gen();
		s[3] = gen();
	}

	// seed from two 64 bit integers
	constexpr void seed(uint64_t x, uint64_t y) noexcept
	{
		// NOTE: there is some arbitrariness in the mixing, but the code below:
		// * ensures even the first sample (which only depends on s[1]) is
		//   affected by both seeds.
		// * there is no obvious symmetry when swapping x and y.
		// * no obvious overlap with the single-uint64_t seeding.
		splitmix64 gx(x);
		splitmix64 gy(y);
		s[0] = gx();
		s[1] = gx() + gy();
		s[2] = gx() + gy();
		s[3] = gy();
	}

	// seed from a random device (taking full 256 bits of entropy)
	void seed(std::random_device &rd)
	{
		static_assert(sizeof(std::random_device::result_type) == 4);
		s[0] = rd() | (uint64_t(rd()) << 32);
		s[1] = rd() | (uint64_t(rd()) << 32);
		s[2] = rd() | (uint64_t(rd()) << 32);
		s[3] = rd() | (uint64_t(rd()) << 32);
	}

	// seed from a string (which might be low-entropy human-readable)
	void seed(std::string_view str) noexcept { set_state(blake3(str)); }

	// set internal state directly. Use with care, there are some bad regions
	// (e.g. all/most bits zero)
	void set_state(std::array<std::byte, 32> const &v) noexcept
	{
		std::memcpy(s, v.data(), 32);
	}

	constexpr void advance() noexcept
	{
		uint64_t t = s[1] << 17;
		s[2] ^= s[0];
		s[3] ^= s[1];
		s[1] ^= s[2];
		s[0] ^= s[3];
		s[2] ^= t;
		s[3] = std::rotl(s[3], 45);
	}

	// this is the '**' output function
	constexpr uint64_t generate() noexcept
	{
		uint64_t result = std::rotl(s[1] * 5, 7) * 9;
		advance();
		return result;
	}

	// this is the '++' output function. Slightly faster than '**', but with
	// a slight statistical weakness in the lowest few bits
	constexpr uint64_t generate_fast() noexcept
	{
		const uint64_t result = std::rotl(s[0] + s[3], 23) + s[0];
		advance();
		return result;
	}

	// generate next value in the random sequence
	constexpr uint64_t operator()() noexcept { return generate(); }

	// uniform [0, m], completely no bias
	constexpr uint64_t uniform(uint64_t m) noexcept
	{
		if (!m)
			return 0;
		// rejection sampling with >= 50% acceptance
		while (true)
			if (uint64_t r = generate() >> std::countl_zero(m); r <= m)
				return r;
	}

	// generate uniform value in [a,b].
	template <typename T> constexpr T uniform(T a, T b) noexcept
	{
		assert(a <= b);

		if constexpr (std::is_floating_point_v<T>)
			return a + uniform<T>() * (b - a);

		else if constexpr (std::is_integral_v<T>)
		{
			if constexpr (sizeof(T) <= 4)
			{
				auto x = generate() & UINT32_MAX;
				auto r =
				    uint64_t(a) + ((x * (uint64_t(b) - uint64_t(a)) + x) >> 32);
				return T(r);
			}
			else
			{
				assert(sizeof(T) <= 8);
				auto x = __int128(generate());
				auto r =
				    __int128(a) + ((x * (__int128(b) - __int128(a)) + x) >> 64);
				return T(r);
			}
		}

		else
			assert(false);
	}

	// generate uniform value in [0,1].
	// Essentially equivalent to
	//     std::uniform_real_distribution<double>(0,1)(*this)
	// But faster.
	template <typename T = double> constexpr T uniform() noexcept
	{
		if constexpr (std::is_floating_point_v<T>)
		{
			// NOTE: the statistical weakness of 'fast' variant is mostly in the
			//       low bits, which are essetially unused when converting to a
			//       floating point number, so it is fine to use here.

			// this version can return 1.0 (depending on rounding mode)
			return generate_fast() * 0x1p-64;

			// this version is strictly in [0,1) (independent of rounding mode)
			// return (generate_fast() >> 11) * 0x1p-53;
		}
		else // simd, vector, complex...
		{
			return T::random_uniform(*this);
		}
	}

	// generate a value with normal/Gaussian distribution (µ=0, σ²=1)
	template <class T = double> T normal()
	{
		if constexpr (std::is_floating_point_v<T>)
			return ziggurat_normal(*this);
		else // simd, vector, complex...
			return T::random_normal(*this);
	}

	// bernoulli with p=1/2
	constexpr bool bernoulli() noexcept
	{
		// NOTE: dont use the low bits on their own. Either high bits or
		//       something like 'popcount%'
		return generate_fast() & (1UL << 63);
	}

	// discards 2^128 values of the random sequence
	//     * returns old value of *this
	//     * should be used just like a .split() function with the restriction
	//       that .jump() should not be used on the split-off generator again
	constexpr xoshiro256 jump() noexcept
	{
		constexpr uint64_t JUMP[] = {0x180ec6d33cfd0aba, 0xd5a61266f0c9392c,
		                             0xa9582618e03fc9aa, 0x39abdc4529b1661c};

		uint64_t s0 = 0;
		uint64_t s1 = 0;
		uint64_t s2 = 0;
		uint64_t s3 = 0;
		for (int i = 0; i < 4; i++)
			for (int b = 0; b < 64; b++)
			{
				if (JUMP[i] & UINT64_C(1) << b)
				{
					s0 ^= s[0];
					s1 ^= s[1];
					s2 ^= s[2];
					s3 ^= s[3];
				}
				(*this)();
			}

		auto r = *this;
		s[0] = s0;
		s[1] = s1;
		s[2] = s2;
		s[3] = s3;
		return r;
	}
};

class uniform_distribution
{
	double a_ = 0.0, b_ = 1.0, w_ = 1.0;

  public:
	using result_type = double;

	// constructors
	uniform_distribution() = default;
	uniform_distribution(double a, double b) : a_(a), b_(b), w_(b - a)
	{
		assert(a <= b);
	}

	// parameters
	double a() const { return a_; }
	double b() const { return b_; }

	// properties
	double min() const { return a_; }
	double max() const { return b_; }
	double mean() const { return 0.5 * (a_ + b_); }
	double variance() const { return (1. / 12.) * (b_ - a_) * (b_ - a_); }
	double skewness() const { return 0.; }
	double exkurtosis() const { return -6. / 5.; }

	// generator
	template <class Rng> double operator()(Rng &rng)
	{
		return a_ + rng.uniform() * w_;
	}
};

class bernoulli_distribution
{
	double p_ = 0.5; // values outside [0,1] are allowed and clamped implicitly

  public:
	using result_type = bool;

	// constructors
	bernoulli_distribution() = default;
	explicit bernoulli_distribution(double p) : p_(p) {}

	// parameters
	double p() const { return std::clamp(p_, 0.0, 1.0); }
	double q() const { return 1 - p(); }

	// properties
	double min() const { return 0; }
	double max() const { return 1; }
	double mean() const { return p(); }
	double variance() const { return p() * q(); }
	double skewness() const { return (q() - p()) / std::sqrt(p() * q()); }
	double exkurtosis() const { return (1 - 6 * p() * q()) / (p() * q()); }

	// generator
	template <class Rng> result_type operator()(Rng &rng)
	{
		return rng.uniform() <= p_;
	}
};

class normal_distribution
{
	double mu_ = 0.0, sigma_ = 1.0;

  public:
	using result_type = double;

	// constuctors
	normal_distribution() = default;
	normal_distribution(double mu, double sigma) : mu_(mu), sigma_(sigma)
	{
		assert(sigma > 0);
	}

	// parameters
	double mu() const { return mu_; }
	double sigma() const { return sigma_; }

	// properties
	double min() const { return -std::numeric_limits<double>::infinity(); }
	double max() const { return std::numeric_limits<double>::infinity(); }
	double mean() const { return mu_; }
	double variance() const { return sigma_ * sigma_; }
	double skewness() const { return 0.0; }
	double exkurtosis() const { return 0.0; }

	// generator
	template <class Rng> result_type operator()(Rng &rng)
	{
		return rng.normal() * sigma_ + mu_;
	}

	// (normalized) pdf
	double pdf(double x)
	{
		return std::exp(-(x - mu_) * (x - mu_) / (2 * sigma_ * sigma_)) /
		       std::sqrt(2 * M_PI * sigma_ * sigma_);
	}
};

class exponential_distribution
{
	double lambda_ = 1.0;

  public:
	using result_type = double;

	// constructors
	exponential_distribution() = default;
	explicit exponential_distribution(double lambda) : lambda_(lambda)
	{
		assert(lambda > 0);
	}

	// parameters
	double lambda() const { return lambda_; }

	// properties
	double min() const { return 0.0; }
	double max() const { return std::numeric_limits<double>::infinity(); }
	double mean() const { return 1.0 / lambda_; }
	double variance() const { return 1.0 / (lambda_ * lambda_); }
	double skewness() const { return 2.0; }
	double exkurtosis() const { return 6.0; }

	// generator
	template <class Rng> result_type operator()(Rng &rng)
	{
		return -std::log(rng.uniform()) / lambda_;
	}

	// (normalized) pdf
	double pdf(double x)
	{
		if (x < 0)
			return 0;
		return std::exp(-x * lambda_) * lambda_;
	}
};

class geometric_distribution
{
	double p_ = 0.5;

  public:
	using result_type = int;

	// constructors
	geometric_distribution() = default;
	geometric_distribution(double p) : p_(p)
	{
		// NOTE: the lower limit is due to the implementation. If p is too
		// small, we would need to generate values outside the range of int.
		assert(1e-3 <= p && p <= 1.0);
	}

	// parameters
	double p() const { return p_; }
	double q() const { return 1.0 - p_; }

	// properties
	double min() const { return 1; }
	double max() const { return std::numeric_limits<double>::infinity(); }
	double mean() const { return 1 / p(); }
	double variance() const { return (1.0 - p()) / (p() * p()); }
	double skewness() const { return (2.0 - p()) / std::sqrt(1.0 - p()); }
	double exkurtosis() const { return 6.0 + p() * p() / (1 - p()); }

	// generator
	template <class Rng> result_type operator()(Rng &rng)
	{
		double u = rng.uniform();
		// TODO: not tested. probably wrong sign or something
		return result_type(1 + std::log(u) / std::log(1 - p()));
	}

	std::vector<double> pdf() const
	{
		static constexpr size_t max_len = 1000;
		static constexpr double min_prob = 1e-30;

		std::vector<double> r;
		r.push_back(0.0);
		for (double v = 1.0; v > min_prob && r.size() < max_len; v *= 1 - p())
			r.push_back(v * p());
		return r;
	}
};

class binomial_distribution
{
	int n_ = 1;
	double p_ = 0.5;

  public:
	using result_type = int;

	// constructors
	binomial_distribution() = default;
	binomial_distribution(int n, double p) : n_(n), p_(p)
	{
		assert(n >= 0);
		assert(0 <= p && p <= 1.0);
	}

	// parameters
	int n() const { return n_; }
	double p() const { return p_; }
	double q() const { return 1.0 - p_; }

	// properties
	double min() const { return 0; }
	double max() const { return n(); }
	double mean() const { return n() * p(); }
	double variance() const { return n() * p() * q(); }
	double skewness() const { return (q() - p()) / std::sqrt(variance()); }
	double exkurtosis() const { return (1.0 - 6 * p() * q()) / variance(); }

	// generator
	template <class Rng> result_type operator()(Rng &rng)
	{
		// TODO:
		// small n -> naive direct simulation
		// large n, large n*p -> gaussian approximation
		// large n, small n*p -> simulate waiting times (geometric distribution)
		int count = 0;
		for (int i = 0; i < n_; ++i)
			if (rng.uniform() <= p_)
				++count;
		return count;
	}

	// probability distribution function (correctly normalized)
	constexpr double pdf(int k) const noexcept
	{
		if (k < 0 || k > n_)
			return 0.0;
		if (k > n_ / 2)
			return binomial_distribution(n_, 1.0 - p_).pdf(n_ - k);

		// (n over k) * p^k * (1-p)^(n-k)
		assert(n_ - k >= k);
		double r = 1.0;
		int rem = n_ - k;
		for (int i = 0; i < k; ++i)
		{
			r *= n_ - k + i + 1;
			r /= i + 1;
			r *= p_;
			while (rem && r > 1)
			{
				rem--;
				r *= 1.0 - p_;
			}
			assert(1.0e-100 < r && r < 1.0e100);
		}
		while (rem)
		{
			rem--;
			r *= 1.0 - p_;
		}
		return r;
	}

	// ditto, returns vector of size n+1
	std::vector<double> pdf() const noexcept
	{
		// The resulting pdf often underflows to 0 on both ends. Therefore, we
		// start in the middle and use an incremental formula from there.
		auto mid = int(p_ * n_);
		auto r = std::vector<double>(n_ + 1);
		r[mid] = pdf(mid);
		for (int k = mid + 1; k <= n_; ++k)
			r[k] = r[k - 1] * (p_ / (1.0 - p_)) * (n_ + 1.0 - k) / k;
		for (int k = mid - 1; k >= 0; --k)
			r[k] = r[k + 1] * ((1.0 - p_) / p_) * (k + 1.0) / (n_ - k);
		return r;
	}
};

class poisson_distribution
{
	double lambda_ = 1.0;

  public:
	using result_type = int;

	// constructors
	poisson_distribution() = default;
	explicit poisson_distribution(double lambda) : lambda_(lambda)
	{
		assert(lambda > 0);
	}

	// parameters
	double lambda() const { return lambda_; }

	// properties
	double min() const { return 0; }
	double max() const { return std::numeric_limits<double>::infinity(); }
	double mean() const { return lambda(); }
	double variance() const { return lambda(); }
	double skewness() const { return 1.0 / std::sqrt(lambda()); }
	double exkurtosis() const { return 1.0 / lambda(); }

	// generator
	template <class Rng> result_type operator()(Rng &rng)
	{
		double L = std::exp(-lambda_);
		double p = rng.uniform();
		int k = 0;
		while (p > L)
		{
			p *= rng.uniform();
			k += 1;
		}
		return k;
	}
};

class truncated_normal_distribution
{
	// TODO: performance can break down if the two limits are close together or
	//       if sampling far into the tail. Fallback could be a simple
	//       exponential proposal

	// parameters of the distribution
	double mean_, stddev_;
	double low_, high_; // normalized to mean/stddev

	std::uniform_real_distribution<double> uniform;
	std::exponential_distribution<double> exponential;

	// performance statistics
	int64_t nSamples = 0, nTries = 0;

	// (x,f(x)) pairs of f(x)=e^(-x^2/2), such that the 2*N+2 upper
	// approximations (2N x rectangles + 2 x exponential) have the same
	// area. should yield ~96% acceptance (~90% without evaluating f)
	static constexpr int N = 32;
	static constexpr double table_x[2 * N + 1] = {
	    -2.2088991613469996798555088, -1.9464639554256921438020565,
	    -1.7605321487820659728268064, -1.6150755480872587551731726,
	    -1.4944865272660961059472554, -1.3906700366261811710537086,
	    -1.2989059026332570543845453, -1.2162057486771537967471211,
	    -1.1405585677177464252394445, -1.0705458139604808487101670,
	    -1.0051286264475409945049639, -0.9435225416179405324508475,
	    -0.8851198584184690287180222, -0.8294394605593851786920640,
	    -0.7760932155237990425671081, -0.7247627832459330710236253,
	    -0.6751831852245773913177646, -0.6271308934056000741736992,
	    -0.5804150181228240335064692, -0.5348706685049481067980362,
	    -0.4903538657056535981591895, -0.4467375851846964155589596,
	    -0.4039086322763870675860141, -0.3617651407382518330540025,
	    -0.3202145421114487829450796, -0.2791718939440860883320001,
	    -0.2385584831563439744813612, -0.1983006408748560979282588,
	    -0.1583287194281477011813734, -0.1185761925313981673632577,
	    -0.0789788471085439537793217, -0.0394740404513923029424662,
	    0.0000000000000000000000000,  0.0394740404513923029424662,
	    0.0789788471085439537793217,  0.1185761925313981673632577,
	    0.1583287194281477011813734,  0.1983006408748560979282588,
	    0.2385584831563439744813612,  0.2791718939440860883320001,
	    0.3202145421114487829450796,  0.3617651407382518330540025,
	    0.4039086322763870675860141,  0.4467375851846964155589596,
	    0.4903538657056535981591895,  0.5348706685049481067980362,
	    0.5804150181228240335064692,  0.6271308934056000741736992,
	    0.6751831852245773913177646,  0.7247627832459330710236253,
	    0.7760932155237990425671081,  0.8294394605593851786920640,
	    0.8851198584184690287180222,  0.9435225416179405324508475,
	    1.0051286264475409945049639,  1.0705458139604808487101670,
	    1.1405585677177464252394445,  1.2162057486771537967471211,
	    1.2989059026332570543845453,  1.3906700366261811710537086,
	    1.4944865272660961059472554,  1.6150755480872587551731726,
	    1.7605321487820659728268064,  1.9464639554256921438020565,
	    2.2088991613469996798555088};
	static constexpr double table_low[2 * N] = {
	    0.0871941748480579986507079, 0.1504144244397940443049223,
	    0.2123038610981274593794731, 0.2713801935617592170277299,
	    0.3273435689467415081331061, 0.3802290003069655597718239,
	    0.4301685062972002231898738, 0.4773151991028322058895413,
	    0.5218177326736637589389453, 0.5638121389746919174509679,
	    0.6034200177680236694377441, 0.6407490519901669671243287,
	    0.6758942960988735968719870, 0.7089396263168475492411578,
	    0.7399591184920328886298624, 0.7690182743388618472684144,
	    0.7961750806125826782846465, 0.8214809108397780763011192,
	    0.8449812876768730110546447, 0.8667165253776934352758185,
	    0.8867222704506056271411144, 0.9050299562436422081151588,
	    0.9216671847173235372141197, 0.9366580463717067359685986,
	    0.9500233872907135082348609, 0.9617810305618204273733857,
	    0.9719459578929604660943619, 0.9805304560384748635197798,
	    0.9875442316181902420869293, 0.9929944970270556052085794,
	    0.9968860293500699344572167, 0.9992212034847719419571082,
	    0.9992212034847719419571082, 0.9968860293500699344572167,
	    0.9929944970270556052085794, 0.9875442316181902420869293,
	    0.9805304560384748635197798, 0.9719459578929604660943619,
	    0.9617810305618204273733857, 0.9500233872907135082348609,
	    0.9366580463717067359685986, 0.9216671847173235372141197,
	    0.9050299562436422081151588, 0.8867222704506056271411144,
	    0.8667165253776934352758185, 0.8449812876768730110546447,
	    0.8214809108397780763011192, 0.7961750806125826782846465,
	    0.7690182743388618472684144, 0.7399591184920328886298624,
	    0.7089396263168475492411578, 0.6758942960988735968719870,
	    0.6407490519901669671243287, 0.6034200177680236694377441,
	    0.5638121389746919174509679, 0.5218177326736637589389453,
	    0.4773151991028322058895413, 0.4301685062972002231898738,
	    0.3802290003069655597718239, 0.3273435689467415081331061,
	    0.2713801935617592170277299, 0.2123038610981274593794731,
	    0.1504144244397940443049223, 0.0871941748480579986507079};
	static constexpr double table_high[2 * N] = {
	    0.1504144244397940443049223, 0.2123038610981274593794731,
	    0.2713801935617592170277299, 0.3273435689467415081331061,
	    0.3802290003069655597718239, 0.4301685062972002231898738,
	    0.4773151991028322058895413, 0.5218177326736637589389453,
	    0.5638121389746919174509679, 0.6034200177680236694377441,
	    0.6407490519901669671243287, 0.6758942960988735968719870,
	    0.7089396263168475492411578, 0.7399591184920328886298624,
	    0.7690182743388618472684144, 0.7961750806125826782846465,
	    0.8214809108397780763011192, 0.8449812876768730110546447,
	    0.8667165253776934352758185, 0.8867222704506056271411144,
	    0.9050299562436422081151588, 0.9216671847173235372141197,
	    0.9366580463717067359685986, 0.9500233872907135082348609,
	    0.9617810305618204273733857, 0.9719459578929604660943619,
	    0.9805304560384748635197798, 0.9875442316181902420869293,
	    0.9929944970270556052085794, 0.9968860293500699344572167,
	    0.9992212034847719419571082, 1.0000000000000000000000000,
	    1.0000000000000000000000000, 0.9992212034847719419571082,
	    0.9968860293500699344572167, 0.9929944970270556052085794,
	    0.9875442316181902420869293, 0.9805304560384748635197798,
	    0.9719459578929604660943619, 0.9617810305618204273733857,
	    0.9500233872907135082348609, 0.9366580463717067359685986,
	    0.9216671847173235372141197, 0.9050299562436422081151588,
	    0.8867222704506056271411144, 0.8667165253776934352758185,
	    0.8449812876768730110546447, 0.8214809108397780763011192,
	    0.7961750806125826782846465, 0.7690182743388618472684144,
	    0.7399591184920328886298624, 0.7089396263168475492411578,
	    0.6758942960988735968719870, 0.6407490519901669671243287,
	    0.6034200177680236694377441, 0.5638121389746919174509679,
	    0.5218177326736637589389453, 0.4773151991028322058895413,
	    0.4301685062972002231898738, 0.3802290003069655597718239,
	    0.3273435689467415081331061, 0.2713801935617592170277299,
	    0.2123038610981274593794731, 0.1504144244397940443049223};

  public:
	using result_type = double;

	/** constructors */
	truncated_normal_distribution()
	    : truncated_normal_distribution(0.0, 1.0, -1.0, 1.0)
	{}
	explicit truncated_normal_distribution(double mean, double stddev = 1.0,
	                                       double low = -1.0, double high = 1.0)
	    : mean_(mean), stddev_(stddev), low_((low - mean) / stddev),
	      high_((high - mean) / stddev), uniform(0.0, 1.0),
	      exponential(table_x[2 * N])
	{
		assert(stddev > 0.0);
		assert(low < high);
	}

	/** parameters */
	double mean() const { return mean_; }
	double stddev() const { return stddev_; }
	double low() const { return low_ * stddev_ + mean_; }
	double high() const { return high_ * stddev_ + mean_; }

	/** support of distribution */
	double min() const { return low(); }
	double max() const { return high(); }

	/** acceptance rate so far */
	double acceptance() const { return (double)nSamples / nTries; }

	/** (non-normalized) probability distribution function */
	double pdf(double x) const
	{
		x = (x - mean_) / stddev_;
		if (x < low_ || x > high_)
			return 0.0;
		return std::exp(-0.5 * x * x);
	}

	/** upper approximation of pdf(x) */
	double pdf_upper(double x) const
	{
		x = (x - mean_) / stddev_;
		if (x < low_ || x > high_)
			return 0.0;
		if (x < table_x[0])
			return std::exp(-x * table_x[0] + 0.5 * (table_x[0] * table_x[0]));
		if (x > table_x[2 * N])
			return std::exp(-x * table_x[2 * N] +
			                0.5 * (table_x[2 * N] * table_x[2 * N]));
		for (int reg = 0; reg < 2 * N; ++reg)
			if (table_x[reg + 1] >= x)
				return table_high[reg];
		return 0.0 / 0.0;
	}

	/** generate next variable */
	template <class Generator> result_type operator()(Generator &rng)
	{
		nSamples += 1;

		int reg_min = -1;
		int reg_max = 2 * N;
		while (table_x[reg_min + 1] <= low_)
			reg_min += 1;
		while (table_x[reg_max] >= high_)
			reg_max -= 1;

		while (true)
		{
			nTries += 1;
			int reg = std::uniform_int_distribution<int>(reg_min, reg_max)(rng);
			if (reg == -1 || reg == 2 * N)
			{
				double x = exponential(rng);

				if (uniform(rng) <= std::exp(-0.5 * x * x))
				{
					x += exponential.lambda();
					if (reg == -1)
						x = -x;
					if (x < low_ || x > high_)
						continue;
					return x * stddev_ + mean_;
				}
			}
			else
			{
				double x = table_x[reg] +
				           uniform(rng) * (table_x[reg + 1] - table_x[reg]);
				if (x < low_ || x > high_)
					continue;
				double y = uniform(rng) * table_high[reg];
				if (y <= table_low[reg] || y <= std::exp(-0.5 * x * x))
					return x * stddev_ + mean_;
			}
		}
	}
};

/**
 * Random numbers with "canonical quartic exponential" distribution
 * P(x) = const * exp(-x^4 - alpha*x^2 - beta*x)
 */
class canonical_quartic_exponential_distribution
{

	double alpha_ = 0.0, beta_ = 0.0; // parameters of the distribution
	int64_t nAccept = 0, nReject = 0; // statistics on the rejection-sampling

  public:
	using result_type = double;

	// constuctors
	canonical_quartic_exponential_distribution() = default;
	canonical_quartic_exponential_distribution(double alpha, double beta)
	    : alpha_(alpha), beta_(beta)
	{}

	// parameters
	double alpha() const { return alpha_; }
	double beta() const { return beta_; }

	// properties
	double min() const { return -std::numeric_limits<double>::infinity(); }
	double max() const { return std::numeric_limits<double>::infinity(); }
	double mean() const { return 0.0 / 0.0; }
	double variance() const { return 0.0 / 0.0; }
	double skewness() const { return 0.0 / 0.0; }
	double exkurtosis() const { return 0.0 / 0.0; }

	// generator
	template <class Rng> result_type operator()(Rng &rng)
	{
		// this parameter is optimal in the case delta=0, for any gamma_
		double sigma =
		    0.5 * std::sqrt((std::sqrt(alpha_ * alpha_ + 4) - alpha_));
		double mu = -beta_ * sigma * sigma;

		// idea: sample a normal distribution with carefully chosen
		// parameters and do accept/reject to get precise distribution.
		double tmp = alpha_ - 1.0 / (2 * sigma * sigma); // gamma' in notes

		while (true)
		{
			double x = rng.normal() * mu + sigma;
			double p =
			    std::exp(-x * x * x * x - tmp * x * x - 0.25 * tmp * tmp);

			assert(p <= 1.0);
			if (rng.uniform() <= p)
			{
				nAccept += 1;
				return x;
			}
			else
				nReject += 1;
		}
	}

	/** non-normalized probability distribution function */
	double pdf(double x)
	{
		auto x2 = x * x;
		return std::exp(-x2 * x2 - alpha_ * x2 - beta_ * x);
	}

	/** acceptance rate so far (hopefully not much below 1.0) */
	double acceptance() const { return (double)nAccept / (nAccept + nReject); }
};

// Auto regressive model AR(p) providing the same interface as the distributions
template <size_t p> class Autoregressive
{
	normal_distribution noise_ = {0.0, 1.0};
	size_t pos = 0;
	std::array<double, p> hist_ = {};
	std::array<double, p> ws_ = {};

  public:
	using result_type = double;

	// constructors
	Autoregressive() = default;
	Autoregressive(std::array<double, p> const &ws) : ws_(ws) {}
	Autoregressive(std::array<double, p> const &ws,
	               normal_distribution const &noise)
	    : noise_(noise), ws_(ws)
	{}

	// parameters
	std::array<double, p> const &weights() const { return ws_; }

	// properties
	double min() const { return -std::numeric_limits<double>::infinity(); }
	double max() const { return std::numeric_limits<double>::infinity(); }
	double mean() const
	{
		double s = 0;
		for (size_t i = 0; i < p; ++i)
			s += ws_[i];
		return noise_.mean() / (1 - s);
	}
	double variance() const
	{
		if (p == 0)
			return noise_.variance();
		else if (p == 1)
			return noise_.variance() / (1 - ws_[0] * ws_[0]);
		else if (p == 2)
			return noise_.variance() * (1 - ws_[1]) / (1 + ws_[1]) /
			       ((1 - ws_[1]) * (1 - ws_[1]) - ws_[0] * ws_[0]);
		else
			return 0.0 / 0.0;
		// TODO: There should be a somewhat nice expression of the general
		//       case, probably as some matrix equation.
	}
	double skewness() const { return 0.0; }
	double exkurtosis() const { return 0.0; }

	// generator
	template <class Rng> result_type operator()(Rng &rng)
	{
		double r = noise_(rng);
		for (size_t i = 0; i < p; ++i)
			r += ws_[i] * hist_[(pos - i - 1 + p) % p];
		hist_[(pos++) % p] = r;
		return r;
	}
};

// deduction guideline
template <size_t N> Autoregressive(double const (&ws)[N]) -> Autoregressive<N>;
template <size_t N>
Autoregressive(double const (&ws)[N],
               normal_distribution const &) -> Autoregressive<N>;

} // namespace util
