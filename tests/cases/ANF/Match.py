# version=2
# > literals and wildcard
# >> code
match command:
    case 0:
        a()
    case 1 | 2:
        b()
    case None:
        c()
    case _:
        d()
# <<

# >> ANF
LY_0 = command
LY_1 = False
LY_2 = LY_0 == 0
if LY_2:
    LY_1 = True
    a()
if not LY_1:
    LY_3 = False
    LY_4 = LY_0 == 1
    if LY_4:
        LY_3 = True
    if not LY_3:
        LY_5 = LY_0 == 2
        if LY_5:
            LY_3 = True
    if LY_3:
        LY_1 = True
        b()
if not LY_1:
    LY_6 = LY_0 is None
    if LY_6:
        LY_1 = True
        c()
if not LY_1:
    d()# <<

# > sequence
# >> code
match point:
    case [x, 0]:
        a(x)
    case [x, *rest]:
        b(x, rest)
# <<

# >> ANF
LY_0 = point
LY_1 = False
LY_2 = __builtin_is_sequence(LY_0)
if LY_2:
    LY_3 = __builtin_len(LY_0)
    LY_4 = LY_3 == 2
    if LY_4:
        LY_5 = __builtin_getitem(LY_0, 0)
        x = LY_5
        LY_6 = __builtin_getitem(LY_0, 1)
        LY_7 = LY_6 == 0
        if LY_7:
            LY_1 = True
            a(x)
if not LY_1:
    LY_8 = __builtin_is_sequence(LY_0)
    if LY_8:
        LY_9 = __builtin_len(LY_0)
        LY_10 = LY_9 >= 1
        if LY_10:
            LY_11 = __builtin_getitem(LY_0, 0)
            x = LY_11
            LY_12 = __builtin_slice(1, None, None)
            LY_13 = __builtin_getitem(LY_0, LY_12)
            rest = __builtin_list(LY_13)
            b(x, rest)# <<

# > mapping
# >> code
match config:
    case {"kind": "circle", "r": r, **others}:
        a(r, others)
# <<

# >> ANF
LY_0 = config
LY_1 = __builtin_is_mapping(LY_0)
if LY_1:
    LY_2 = __builtin_len(LY_0)
    LY_3 = LY_2 >= 2
    if LY_3:
        LY_4 = "kind" in LY_0
        if LY_4:
            LY_5 = __builtin_getitem(LY_0, "kind")
            LY_6 = LY_5 == "circle"
            if LY_6:
                LY_7 = "r" in LY_0
                if LY_7:
                    LY_8 = __builtin_getitem(LY_0, "r")
                    r = LY_8
                    others = __builtin_mapping_rest(LY_0, ("kind", "r"))
                    a(r, others)# <<

# > class and guard
# >> code
match shape:
    case Point(x, y=0) if x > 0:
        a(x)
    case str(s):
        b(s)
# <<

# >> ANF
LY_0 = shape
LY_1 = False
LY_2 = __builtin_isinstance(LY_0, Point)
if LY_2:
    LY_3 = __builtin_match_args(Point, 1)
    LY_4 = __builtin_getitem(LY_3, 0)
    LY_5 = __builtin_hasattr(LY_0, LY_4)
    if LY_5:
        LY_6 = __builtin_getattr(LY_0, LY_4)
        x = LY_6
        LY_7 = __builtin_hasattr(LY_0, "y")
        if LY_7:
            LY_8 = __builtin_getattr(LY_0, "y")
            LY_9 = LY_8 == 0
            if LY_9:
                LY_10 = x > 0
                if LY_10:
                    LY_1 = True
                    a(x)
if not LY_1:
    LY_11 = __builtin_isinstance(LY_0, str)
    if LY_11:
        s = LY_0
        b(s)# <<

# > capture and as
# >> code
match value:
    case [1, 2] as pair:
        a(pair)
    case other:
        b(other)
# <<

# >> ANF
LY_0 = value
LY_1 = False
LY_2 = __builtin_is_sequence(LY_0)
if LY_2:
    LY_3 = __builtin_len(LY_0)
    LY_4 = LY_3 == 2
    if LY_4:
        LY_5 = __builtin_getitem(LY_0, 0)
        LY_6 = LY_5 == 1
        if LY_6:
            LY_7 = __builtin_getitem(LY_0, 1)
            LY_8 = LY_7 == 2
            if LY_8:
                pair = LY_0
                LY_1 = True
                a(pair)
if not LY_1:
    other = LY_0
    b(other)# <<

