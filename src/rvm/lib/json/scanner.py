"""JSON token scanner
"""
import _json

__all__ = ['make_scanner']


def c_make_scanner(context, _scan=_json.scan_once):
    # the native scanner (_json.scan_once) reads the whole value
    strict = bool(context.strict)
    object_hook = context.object_hook
    object_pairs_hook = context.object_pairs_hook
    parse_float = context.parse_float
    parse_int = context.parse_int
    parse_constant = context.parse_constant

    def scan_once(string, idx):
        return _scan(string, idx, strict, object_hook, object_pairs_hook,
                     parse_float, parse_int, parse_constant)
    return scan_once


make_scanner = c_make_scanner
