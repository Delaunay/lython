# math functions like CPython 3.12: range / domain errors (math_1 / math_2), gamma, log of big ints,
# the argument errors
import math


class A:
    def __floor__(self):
        return "fl"

    def __ceil__(self):
        return "ce"

    def __trunc__(self):
        return "tr"

    def __float__(self):
        return 2.5


class I:
    def __index__(self):
        return 7


class Idx:
    def __index__(self):
        return 3


class Bad:
    def __float__(self):
        return 1


class F(float):
    def __floor__(self):
        return "F.floor"


class G(float):
    pass


class N(int):
    pass


# 12 digits: the last digits of the libm functions can differ between platforms
def t(s, f):
    try:
        r = f()
        if isinstance(r, float) and r == r and r not in (math.inf, -math.inf):
            r = "%.12g" % r
        print(s, "->", r)
    except Exception as e:
        print(s, "!!", type(e).__name__, e)


t('math.exp(1000)', lambda: math.exp(1000))
t('math.exp(-math.inf)', lambda: math.exp(-math.inf))
t('math.exp(math.nan)', lambda: math.exp(math.nan))
t('math.hypot(1e308,1e308)', lambda: math.hypot(1e308,1e308))
t('math.hypot()', lambda: math.hypot())
t('math.hypot(3)', lambda: math.hypot(3))
t('math.hypot(-3)', lambda: math.hypot(-3))
t('math.hypot(math.inf, math.nan)', lambda: math.hypot(math.inf, math.nan))
t('math.acos(2)', lambda: math.acos(2))
t('math.sqrt(-1)', lambda: math.sqrt(-1))
t('math.log(0)', lambda: math.log(0))
t('math.log(-1)', lambda: math.log(-1))
t('math.log(0.0)', lambda: math.log(0.0))
t('math.log(10, 0)', lambda: math.log(10, 0))
t('math.log(10, 1)', lambda: math.log(10, 1))
t('math.log(1, 1)', lambda: math.log(1, 1))
t('math.log(2**2000)', lambda: math.log(2**2000))
t('math.log(2**2000, 2)', lambda: math.log(2**2000, 2))
t('math.log(-2**2000)', lambda: math.log(-2**2000))
t('math.log(math.inf)', lambda: math.log(math.inf))
t("math.log('a')", lambda: math.log('a'))
t('math.gamma(0)', lambda: math.gamma(0))
t('math.gamma(-1)', lambda: math.gamma(-1))
t('math.gamma(-0.0)', lambda: math.gamma(-0.0))
t('math.gamma(200)', lambda: math.gamma(200))
t('math.gamma(math.inf)', lambda: math.gamma(math.inf))
t('math.gamma(-math.inf)', lambda: math.gamma(-math.inf))
t('math.gamma(-1.5)', lambda: math.gamma(-1.5))
t('math.erf(math.inf)', lambda: math.erf(math.inf))
t('math.sin(math.inf)', lambda: math.sin(math.inf))
t('math.cosh(1000)', lambda: math.cosh(1000))
t('math.sinh(-1000)', lambda: math.sinh(-1000))
t('math.cbrt(-27)', lambda: math.cbrt(-27))
t('math.fmod(1, 0)', lambda: math.fmod(1, 0))
t('math.fmod(math.inf, 1)', lambda: math.fmod(math.inf, 1))
t('math.fmod(1, math.inf)', lambda: math.fmod(1, math.inf))
t('math.remainder(1, 0)', lambda: math.remainder(1, 0))
t('math.remainder(math.inf, 1)', lambda: math.remainder(math.inf, 1))
t('math.remainder(5, 3)', lambda: math.remainder(5, 3))
t('math.copysign(1, -0.0)', lambda: math.copysign(1, -0.0))
t('math.ldexp(1, 2000)', lambda: math.ldexp(1, 2000))
t('math.ldexp(1, -2000)', lambda: math.ldexp(1, -2000))
t('math.ldexp(1, 2**100)', lambda: math.ldexp(1, 2**100))
t('math.ldexp(1, -2**100)', lambda: math.ldexp(1, -2**100))
t('math.ldexp(0, 2**100)', lambda: math.ldexp(0, 2**100))
t('math.ldexp(1.5, 2.0)', lambda: math.ldexp(1.5, 2.0))
t('math.ldexp(math.inf, -5)', lambda: math.ldexp(math.inf, -5))
t("math.ldexp(1,'a')", lambda: math.ldexp(1,'a'))
t('math.isfinite(2**2000)', lambda: math.isfinite(2**2000))
t('math.sqrt(2**2000)', lambda: math.sqrt(2**2000))
t('math.exp(2**2000)', lambda: math.exp(2**2000))
t('math.degrees(1e308)', lambda: math.degrees(1e308))
t('math.fabs(-2**70)', lambda: math.fabs(-2**70))
t('math.pow(2, 0.5)', lambda: math.pow(2, 0.5))
t("math.copysign(3, 'a')", lambda: math.copysign(3, 'a'))
t("math.cos('a')", lambda: math.cos('a'))
t('math.sqrt(A())', lambda: math.sqrt(A()))
t('math.ldexp(True, 3)', lambda: math.ldexp(True, 3))
t('math.ldexp(1, True)', lambda: math.ldexp(1, True))
t('math.ldexp(5e-324, -1)', lambda: math.ldexp(5e-324, -1))
t('math.ldexp(-1.0, 1025)', lambda: math.ldexp(-1.0, 1025))
t('math.log(I())', lambda: math.log(I()))
t('math.log(True)', lambda: math.log(True))
t('math.log(0, 10)', lambda: math.log(0, 10))
t('math.log(8, 2)', lambda: math.log(8, 2))
t('math.log(2**3000, 2**1500)', lambda: math.log(2**3000, 2**1500))
t('math.log(10**400, 10)', lambda: math.log(10**400, 10))
t('math.log(1.0)', lambda: math.log(1.0))
t('math.copysign(math.nan, -1)', lambda: math.copysign(math.nan, -1))
t('math.copysign(1, math.nan)', lambda: math.copysign(1, math.nan))
t('math.remainder(1, math.inf)', lambda: math.remainder(1, math.inf))
t('math.remainder(math.inf, math.nan)', lambda: math.remainder(math.inf, math.nan))
t('math.fmod(-5, 3)', lambda: math.fmod(-5, 3))
t('math.fmod(math.nan, 0)', lambda: math.fmod(math.nan, 0))
t('math.fmod(5, -0.0)', lambda: math.fmod(5, -0.0))
t("math.hypot(1, 'a')", lambda: math.hypot(1, 'a'))
t('math.hypot(3, 4)', lambda: math.hypot(3, 4))
t('math.hypot(1e-320, 1e-320)', lambda: math.hypot(1e-320, 1e-320))
t('math.hypot(1, 2, 3)', lambda: math.hypot(1, 2, 3))
t('math.hypot(2**2000)', lambda: math.hypot(2**2000))
t('math.hypot(1.5, 2**70)', lambda: math.hypot(1.5, 2**70))
t('math.exp(1, 2)', lambda: math.exp(1, 2))
t('math.ldexp(1)', lambda: math.ldexp(1))
t('math.gamma(171.5)', lambda: math.gamma(171.5))
t('math.gamma(-200.5)', lambda: math.gamma(-200.5))
t('math.erf(0.5)', lambda: math.erf(0.5))
t('math.cosh(-math.inf)', lambda: math.cosh(-math.inf))
t('math.sinh(math.nan)', lambda: math.sinh(math.nan))
t('math.tan(math.inf)', lambda: math.tan(math.inf))
t('math.cbrt(math.inf)', lambda: math.cbrt(math.inf))
t('math.isfinite(5)', lambda: math.isfinite(5))
t("math.isnan('a')", lambda: math.isnan('a'))
t('math.isinf(I())', lambda: math.isinf(I()))
t('math.degrees(math.pi)', lambda: math.degrees(math.pi))
t('math.radians(180)', lambda: math.radians(180))
t('math.degrees(1)', lambda: math.degrees(1))
t('math.radians(1)', lambda: math.radians(1))
t('math.log()', lambda: math.log())
t('math.log(1,2,3)', lambda: math.log(1,2,3))
t('math.isnan()', lambda: math.isnan())
t('math.degrees(1,2)', lambda: math.degrees(1,2))
t('math.copysign(1)', lambda: math.copysign(1))
t('math.fmod(1)', lambda: math.fmod(1))
t('math.remainder()', lambda: math.remainder())
t('math.gamma()', lambda: math.gamma())
t('math.hypot(x=1)', lambda: math.hypot(x=1))
t('math.pow(1)', lambda: math.pow(1))
t('math.sqrt(Idx())', lambda: math.sqrt(Idx()))
t('math.sqrt(Bad())', lambda: math.sqrt(Bad()))
t('math.sqrt(1j)', lambda: math.sqrt(1j))
t('math.ldexp(1.0, N(3))', lambda: math.ldexp(1.0, N(3)))
t('math.ldexp(3, -1074)', lambda: math.ldexp(3, -1074))
t('math.ldexp(1.0, -1075)', lambda: math.ldexp(1.0, -1075))
t('math.ldexp(1.0, 1023)', lambda: math.ldexp(1.0, 1023))
t('math.ldexp(-0.0, 5)', lambda: math.ldexp(-0.0, 5))
t('math.ldexp(math.nan, 3)', lambda: math.ldexp(math.nan, 3))
t('math.log(100, 10)', lambda: math.log(100, 10))
t('math.log(N(8), 2)', lambda: math.log(N(8), 2))
t('math.log(2**1024)', lambda: math.log(2**1024))
t('math.log(2**1024, 2**512)', lambda: math.log(2**1024, 2**512))
t('math.log(math.nan)', lambda: math.log(math.nan))
t('math.log(-math.inf)', lambda: math.log(-math.inf))
t('math.exp(709)', lambda: math.exp(709))
t('math.exp(710)', lambda: math.exp(710))
t('math.exp(-1000)', lambda: math.exp(-1000))
t('math.sqrt(-0.0)', lambda: math.sqrt(-0.0))
t('math.sqrt(math.inf)', lambda: math.sqrt(math.inf))
t('math.sqrt(-math.inf)', lambda: math.sqrt(-math.inf))
t('math.cos(math.inf)', lambda: math.cos(math.inf))
t('math.atan(math.inf)', lambda: math.atan(math.inf))
t('math.asin(-1.5)', lambda: math.asin(-1.5))
t('math.acos(math.nan)', lambda: math.acos(math.nan))
t('math.cosh(710)', lambda: math.cosh(710))
t('math.sinh(710.5)', lambda: math.sinh(710.5))
t('math.cbrt(8)', lambda: math.cbrt(8))
t('math.cbrt(-math.inf)', lambda: math.cbrt(-math.inf))
t('math.erf(-math.inf)', lambda: math.erf(-math.inf))
t('math.fmod(7, 3)', lambda: math.fmod(7, 3))
t('math.fmod(-7, math.inf)', lambda: math.fmod(-7, math.inf))
t('math.fmod(math.inf, math.inf)', lambda: math.fmod(math.inf, math.inf))
t('math.fmod(1, math.nan)', lambda: math.fmod(1, math.nan))
t('math.remainder(7, 2)', lambda: math.remainder(7, 2))
t('math.remainder(6, 4)', lambda: math.remainder(6, 4))
t('math.remainder(-math.inf, 2)', lambda: math.remainder(-math.inf, 2))
t('math.remainder(3, -0.0)', lambda: math.remainder(3, -0.0))
t('math.copysign(math.inf, -2)', lambda: math.copysign(math.inf, -2))
t('math.copysign(-0.0, 1)', lambda: math.copysign(-0.0, 1))
t('math.hypot(1e308, 1e308)', lambda: math.hypot(1e308, 1e308))
t('math.hypot(-1e308, 1e308, 1e308)', lambda: math.hypot(-1e308, 1e308, 1e308))
t('math.hypot(math.nan, math.inf)', lambda: math.hypot(math.nan, math.inf))
t('math.hypot(math.nan, 1)', lambda: math.hypot(math.nan, 1))
t('math.hypot(3, 4, 12)', lambda: math.hypot(3, 4, 12))
t('math.hypot(1.5)', lambda: math.hypot(1.5))
t('math.hypot(1e-310, 1e-310)', lambda: math.hypot(1e-310, 1e-310))
t('math.hypot(True, True)', lambda: math.hypot(True, True))
t('math.degrees(math.tau)', lambda: math.degrees(math.tau))
t('math.radians(-90)', lambda: math.radians(-90))
t('math.degrees(math.inf)', lambda: math.degrees(math.inf))
t('math.isinf(-math.inf)', lambda: math.isinf(-math.inf))
t('math.isnan(math.nan)', lambda: math.isnan(math.nan))
t('math.isfinite(math.nan)', lambda: math.isfinite(math.nan))
t('math.isfinite(1e308)', lambda: math.isfinite(1e308))
t('math.log2(2**2000)', lambda: math.log2(2**2000))
t('math.log10(10**500)', lambda: math.log10(10**500))
t('math.lgamma(0)', lambda: math.lgamma(0))
t('math.lgamma(-1)', lambda: math.lgamma(-1))
t('math.lgamma(1e308)', lambda: math.lgamma(1e308))
t('math.lgamma(-math.inf)', lambda: math.lgamma(-math.inf))
t('math.erfc(-math.inf)', lambda: math.erfc(-math.inf))
t('math.atanh(1)', lambda: math.atanh(1))
t('math.log1p(-1)', lambda: math.log1p(-1))
t('math.log1p(-2)', lambda: math.log1p(-2))
t('math.tanh(1000)', lambda: math.tanh(1000))
t('math.expm1(1000)', lambda: math.expm1(1000))
t('math.exp2(2000)', lambda: math.exp2(2000))
t('math.acosh(0)', lambda: math.acosh(0))
t('math.atan2(1e308, 1e-308)', lambda: math.atan2(1e308, 1e-308))
t('math.log10(-5)', lambda: math.log10(-5))
t('math.log2(0)', lambda: math.log2(0))
t('math.log2(2**1100+1)', lambda: math.log2(2**1100+1))
t('math.atan2(math.nan, 1)', lambda: math.atan2(math.nan, 1))
t('math.lgamma(-0.5)', lambda: math.lgamma(-0.5))
t('math.lgamma(1)', lambda: math.lgamma(1))
t('math.lgamma(2)', lambda: math.lgamma(2))
t('math.lgamma(-2.5)', lambda: math.lgamma(-2.5))
t('math.erfc(30)', lambda: math.erfc(30))
t('math.expm1(-math.inf)', lambda: math.expm1(-math.inf))
t('math.atanh(-1)', lambda: math.atanh(-1))
t('math.atanh(2)', lambda: math.atanh(2))
t('math.asinh(-math.inf)', lambda: math.asinh(-math.inf))
t('math.acosh(math.inf)', lambda: math.acosh(math.inf))
t('math.log1p(math.inf)', lambda: math.log1p(math.inf))
t('math.exp2(-math.inf)', lambda: math.exp2(-math.inf))
t('math.atan2(1)', lambda: math.atan2(1))
t('math.lgamma(1,2)', lambda: math.lgamma(1,2))
t('math.log2(2**1024)', lambda: math.log2(2**1024))
t('math.log10(2**1024)', lambda: math.log10(2**1024))
t('math.log2(-0.0)', lambda: math.log2(-0.0))
t('math.log10(math.inf)', lambda: math.log10(math.inf))
t('math.log1p(-0.5)', lambda: math.log1p(-0.5))
t('math.log2(1024)', lambda: math.log2(1024))
t('math.log10(1000)', lambda: math.log10(1000))
t('math.tanh(-math.inf)', lambda: math.tanh(-math.inf))
t('math.expm1(709)', lambda: math.expm1(709))
t('math.expm1(710)', lambda: math.expm1(710))
t('math.exp2(1023)', lambda: math.exp2(1023))
t('math.exp2(1024)', lambda: math.exp2(1024))
t('math.exp2(-1080)', lambda: math.exp2(-1080))
t('math.acosh(1)', lambda: math.acosh(1))
t('math.asinh(0)', lambda: math.asinh(0))
t('math.atanh(0.5)', lambda: math.atanh(0.5))
t('math.atanh(-1.0)', lambda: math.atanh(-1.0))
t('math.erfc(math.inf)', lambda: math.erfc(math.inf))
t('math.erfc(math.nan)', lambda: math.erfc(math.nan))
t('math.atan2(0.0, -0.0)', lambda: math.atan2(0.0, -0.0))
t('math.atan2(-math.inf, math.inf)', lambda: math.atan2(-math.inf, math.inf))
