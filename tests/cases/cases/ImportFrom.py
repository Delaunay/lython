# version=2
# > 
# >> code
from aa.b import c as d, e.f as g# <<

# >> error:: ModuleNotFoundError: No module named 'aa.b'

# > 
# >> code
from import_test import cls as Klass, fun as Fun, ann as Ann, var as Var# <<


# > 
# >> code
from aa.b import c as d, e.f as g# <<

# >> call
fun()# <<

# >> error:: ModuleNotFoundError: No module named 'aa.b'

# > 
# >> code
from import_test import cls as Klass, fun as Fun, ann as Ann, var as Var# <<

# >> call
fun()# <<



# > sema: import * in a function
# >> code
def fun():
    from import_test import *
# <<

# >> error:: SyntaxError: import * only allowed at module level


# > sema: from __future__ import braces
# >> code
from __future__ import braces
# <<

# >> error:: SyntaxError: not a chance


# > sema: unknown future feature
# >> code
from __future__ import nope
# <<

# >> error:: SyntaxError: future feature nope is not defined


# > sema: future imports come first
# >> code
x = 1
from __future__ import annotations
# <<

# >> error:: SyntaxError: from __future__ imports must occur at the beginning of the file


# > sema: future imports at the top of the module
# >> code
from __future__ import annotations
from __future__ import generator_stop
x = 1
# <<

# > sema: a store on a class of an imported module keeps its attributes
# >> code
from import_test import holder
h = holder()
h.declared = 1
h.declared + 1
h.fresh = 1
h.fresh + 1
holder.declared = 1
holder.declared + 1
# <<
