# version=2
# > expressions are lowered
# >> code
x = <div class={a + b}>text {c * 2} <span/></div># <<

# >> ANF
LY_0 = a + b
LY_1 = c * 2
x = <div class={LY_0}>text {LY_1} <span/></div># <<

