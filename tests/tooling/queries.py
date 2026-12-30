import mod
import alias
import sys


def f(a, b=1):
    return a + b


def g():
    f(1)


def h():
    g()


class C:
    def m(self):
        f(self)


alias = f


def use():
    # the call of the alias is a call of `f`: the index reads it through the binding
    alias(1)
    obj = C()
    obj.method()


def rec(n):
    return rec(n - 1)


def apply(fn, x):
    return fn(x)


apply(f, 2)


def never_used():
    return 1


class Unused:
    def __init__(self):
        self.x = 1

    def __repr__(self):
        return "Unused"

    def dead(self):
        return 2


def deco(d):
    return d


@deco
def decorated():
    return 3


class Base:
    pass


class Derived(Base):
    pass


def dynamic():
    obj = C()
    setattr(obj, "name", "x")
    return obj


def many():
    f(1)
    f(2)
    f(3)
    f(4)
    f(5)
    f(6)
    f(7)
    f(8)
    f(9)
    f(10)
    f(11)
    f(12)
    f(13)
    f(14)
    f(15)
    f(16)
    f(17)
    f(18)
    f(19)
    f(20)
    f(21)
    f(22)
    f(23)
    f(24)
    f(25)
    f(26)
    f(27)
    f(28)
    f(29)
    f(30)
    f(31)
    f(32)
    f(33)
    f(34)
    f(35)
    f(36)
    f(37)
    f(38)
    f(39)
    f(40)
    f(41)
    f(42)
    f(43)
    f(44)
    f(45)
    f(46)
    f(47)
    f(48)
    f(49)
    f(50)
    f(51)
    f(52)
    f(53)
    f(54)
    f(55)
    f(56)
    f(57)
    f(58)
    f(59)
    f(60)
    f(61)
    f(62)
    f(63)
    f(64)
    f(65)
    f(66)
    f(67)
    f(68)
    f(69)
    f(70)
    f(71)
    f(72)
    f(73)
    f(74)
    f(75)
    f(76)
    f(77)
    f(78)
    f(79)
    f(80)
    f(81)
    f(82)
    f(83)
    f(84)
    f(85)
    f(86)
    f(87)
    f(88)
    f(89)
    f(90)
    f(91)
    f(92)
    f(93)
    f(94)
    f(95)
    f(96)
    f(97)
    f(98)
    f(99)
    f(100)
    f(101)
    f(102)
    f(103)
    f(104)
    f(105)
    f(106)
    f(107)
    f(108)
    f(109)
    f(110)
    f(111)
    f(112)
    f(113)
    f(114)
    f(115)
    f(116)
    f(117)
    f(118)
    f(119)
    f(120)
    f(121)
    f(122)
    f(123)
    f(124)
    f(125)
    f(126)
    f(127)
    f(128)
    f(129)
    f(130)
    f(131)
    f(132)
    f(133)
    f(134)
    f(135)
    f(136)
    f(137)
    f(138)
    f(139)
    f(140)
    f(141)
    f(142)
    f(143)
    f(144)
    f(145)
    f(146)
    f(147)
    f(148)
    f(149)
    f(150)
    f(151)
    f(152)
    f(153)
    f(154)
    f(155)
    f(156)
    f(157)
    f(158)
    f(159)
    f(160)
    f(161)
    f(162)
    f(163)
    f(164)
    f(165)
    f(166)
    f(167)
    f(168)
    f(169)
    f(170)
    f(171)
    f(172)
    f(173)
    f(174)
    f(175)
    f(176)
    f(177)
    f(178)
    f(179)
    f(180)
    f(181)
    f(182)
    f(183)
    f(184)
    f(185)
    f(186)
    f(187)
    f(188)
    f(189)
    f(190)
    f(191)
    f(192)
    f(193)
    f(194)
    f(195)
    f(196)
    f(197)
    f(198)
    f(199)
    f(200)


def late():
    getattr(mod, "f")(1)
    obj = C()
    obj.method()
    mod.k()


def through_alias():
    # the callee of the call of the alias is `f`, the definition the alias reads
    alias(2)


def deep_1():
    deep_2()


def deep_2():
    deep_3()


def deep_3():
    deep_4()


def deep_4():
    deep_5()


def deep_5():
    deep_6()


def deep_6():
    deep_7()


def deep_7():
    deep_8()


def deep_8():
    deep_9()


def deep_9():
    deep_10()


def deep_10():
    deep_11()


def deep_11():
    deep_12()


def deep_12():
    deep_13()


def deep_13():
    f()


def deep():
    deep_1()

