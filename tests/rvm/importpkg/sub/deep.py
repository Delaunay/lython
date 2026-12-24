from ..base import public
from .. import helpers
from ..base import (
    VALUE as v,
    public as p,
)

DEEP = public + "-" + str(helpers.double(2)) + "-" + str(v) + p


# classes of a submodule (tests/rvm/class_module.py)
class Deep:
    class Nested:
        pass


class DeepError(Exception):
    pass


Made = type("Made", (), {})
