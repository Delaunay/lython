//
// copy: python code compiled when the module is first imported (frozen.h)
//
// Like CPython's Lib/copy.py; the instances without their own __reduce_ex__ / __reduce__ are
// copied by cls.__new__(cls) and their state (__getstate__, the __dict__ and the __slots__)
// instead of the pickle protocol of object.__reduce_ex__
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

char const* const frozen_copy = R"PY("""Generic (shallow and deep) copying operations."""

import types

__all__ = ["Error", "copy", "deepcopy"]


class Error(Exception):
    pass


error = Error

_atomic_types = {
    type(None), type(Ellipsis), type(NotImplemented), int, float, bool, complex, bytes, str,
    type, range, types.BuiltinFunctionType, types.FunctionType, property,
}
_shallow = {
    list: list.copy, dict: dict.copy, set: set.copy,
}


def copy(x):
    """Shallow copy operation on arbitrary Python objects."""
    cls = type(x)
    if cls in _atomic_types or cls is tuple or cls is frozenset or issubclass(cls, type):
        return x
    copier = _shallow.get(cls)
    if copier is not None:
        return copier(x)
    copier = getattr(cls, "__copy__", None)
    if copier is not None:
        return copier(x)
    return _copy_object(x, False, None)


def deepcopy(x, memo=None, _nil=[]):
    """Deep copy operation on arbitrary Python objects."""
    if memo is None:
        memo = {}
    d = id(x)
    y = memo.get(d, _nil)
    if y is not _nil:
        return y
    cls = type(x)
    copier = _deepcopy_dispatch.get(cls)
    if copier is not None:
        y = copier(x, memo)
    elif cls in _atomic_types or issubclass(cls, type):
        y = x
    else:
        copier = getattr(x, "__deepcopy__", None)
        if copier is not None and not isinstance(x, type):
            y = copier(memo)
        else:
            y = _copy_object(x, True, memo)
    if y is not x:
        memo[d] = y
        _keep_alive(x, memo)
    return y


def _deepcopy_list(x, memo):
    y = []
    memo[id(x)] = y
    append = y.append
    for a in x:
        append(deepcopy(a, memo))
    return y


def _deepcopy_tuple(x, memo):
    y = [deepcopy(a, memo) for a in x]
    try:
        return memo[id(x)]
    except KeyError:
        pass
    for k, j in zip(x, y):
        if k is not j:
            y = tuple(y)
            break
    else:
        y = x
    return y


def _deepcopy_dict(x, memo):
    y = {}
    memo[id(x)] = y
    for key, value in x.items():
        y[deepcopy(key, memo)] = deepcopy(value, memo)
    return y


def _deepcopy_set(x, memo):
    y = set()
    memo[id(x)] = y
    for value in x:
        y.add(deepcopy(value, memo))
    return y


def _deepcopy_frozenset(x, memo):
    return frozenset(deepcopy(value, memo) for value in x)


def _deepcopy_method(x, memo):
    return type(x)(x.__func__, deepcopy(x.__self__, memo))


_deepcopy_dispatch = {
    list: _deepcopy_list, tuple: _deepcopy_tuple, dict: _deepcopy_dict, set: _deepcopy_set,
    frozenset: _deepcopy_frozenset, types.MethodType: _deepcopy_method,
}


def _keep_alive(x, memo):
    try:
        memo[id(memo)].append(x)
    except KeyError:
        memo[id(memo)] = [x]


def _defines(cls, name):
    """cls (or a base other than object) defines name"""
    for base in cls.__mro__:
        if base is object:
            return False
        if name in base.__dict__:
            return True
    return False


def _slot_names(cls):
    names = []
    for base in cls.__mro__:
        slots = base.__dict__.get("__slots__", ())
        if isinstance(slots, str):
            slots = (slots,)
        for name in slots:
            if name in ("__dict__", "__weakref__"):
                continue
            if name.startswith("__") and not name.endswith("__"):
                name = "_%s%s" % (base.__name__.lstrip("_"), name)
            names.append(name)
    return names


def _copy_object(x, deep, memo):
    cls = type(x)
    if _defines(cls, "__reduce_ex__") or _defines(cls, "__reduce__"):
        reductor = getattr(x, "__reduce_ex__", None)
        rv = reductor(4) if reductor is not None else x.__reduce__()
        if isinstance(rv, str):
            return x
        return _reconstruct(x, memo if deep else None, *rv)

    # the builtin value of an instance of a subclass of a builtin type
    if isinstance(x, (int, float, complex, str, bytes, tuple, frozenset)):
        base = next(b for b in cls.__mro__ if b in (int, float, complex, str, bytes, tuple, frozenset, bool))
        value = base(x)
        if deep and base in (tuple, frozenset):
            value = deepcopy(value, memo)
        y = cls.__new__(cls, value)
    else:
        y = cls.__new__(cls)
    if deep:
        memo[id(x)] = y
    if isinstance(x, list):
        y.extend(deepcopy(v, memo) for v in x) if deep else y.extend(x)
    elif isinstance(x, dict):
        for key, value in x.items():
            if deep:
                key = deepcopy(key, memo)
                value = deepcopy(value, memo)
            y[key] = value
    elif isinstance(x, set):
        y.update(deepcopy(v, memo) for v in x) if deep else y.update(x)

    if _defines(cls, "__getstate__"):
        state = x.__getstate__()
    else:
        state = getattr(x, "__dict__", None) or None
        slots = {}
        for name in _slot_names(cls):
            try:
                slots[name] = getattr(x, name)
            except AttributeError:
                pass
        if slots:
            state = (state, slots)
    if state is not None and state is not False:
        if deep:
            state = deepcopy(state, memo)
        _set_state(y, state)
    return y


def _set_state(y, state):
    if hasattr(y, "__setstate__"):
        y.__setstate__(state)
        return
    if isinstance(state, tuple) and len(state) == 2:
        state, slotstate = state
    else:
        slotstate = None
    if state is not None:
        y.__dict__.update(state)
    if slotstate is not None:
        for key, value in slotstate.items():
            setattr(y, key, value)


def _reconstruct(x, memo, func, args, state=None, listiter=None, dictiter=None, *, deepcopy=deepcopy):
    deep = memo is not None
    if deep and args:
        args = deepcopy(args, memo)
    y = func(*args)
    if deep:
        memo[id(x)] = y
    if state is not None:
        if deep:
            state = deepcopy(state, memo)
        _set_state(y, state)
    if listiter is not None:
        if deep:
            for item in listiter:
                item = deepcopy(item, memo)
                y.append(item)
        else:
            for item in listiter:
                y.append(item)
    if dictiter is not None:
        if deep:
            for key, value in dictiter:
                key = deepcopy(key, memo)
                value = deepcopy(value, memo)
                y[key] = value
        else:
            for key, value in dictiter:
                y[key] = value
    return y
)PY";

}  // namespace rvm
}  // namespace lython
