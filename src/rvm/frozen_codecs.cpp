//
// codecs: python code compiled when the module is first imported (frozen.h). Not CPython's
// module (which sits on the C _codecs): the registry of the codecs of the VM (utf-8, ascii,
// latin-1: str.encode / bytes.decode) with CPython's classes (CodecInfo, IncrementalEncoder /
// Decoder, BufferedIncrementalDecoder, StreamReader / Writer), lookup / getincrementaldecoder /
// encode / decode / register (search functions), the error handlers (lookup_error,
// register_error) and the BOM constants. The utf-8 incremental decoder keeps an incomplete
// trailing sequence for the next chunk (io.TextIOWrapper).
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

char const* const frozen_codecs = R"PY(
__all__ = ['register', 'lookup', 'open', 'EncodedFile', 'BOM', 'BOM_BE', 'BOM_LE', 'BOM32_BE', 'BOM32_LE', 'BOM64_BE', 'BOM64_LE', 'BOM_UTF8', 'BOM_UTF16', 'BOM_UTF16_LE', 'BOM_UTF16_BE', 'BOM_UTF32', 'BOM_UTF32_LE', 'BOM_UTF32_BE', 'CodecInfo', 'Codec', 'IncrementalEncoder', 'IncrementalDecoder', 'StreamReader', 'StreamWriter', 'StreamReaderWriter', 'StreamRecoder', 'getencoder', 'getdecoder', 'getincrementalencoder', 'getincrementaldecoder', 'getreader', 'getwriter', 'encode', 'decode', 'iterencode', 'iterdecode', 'strict_errors', 'ignore_errors', 'replace_errors', 'xmlcharrefreplace_errors', 'backslashreplace_errors', 'namereplace_errors', 'register_error', 'lookup_error']
import sys
BOM_UTF8 = b'\xef\xbb\xbf'
BOM_LE = BOM_UTF16_LE = b'\xff\xfe'
BOM_BE = BOM_UTF16_BE = b'\xfe\xff'
BOM_UTF32_LE = b'\xff\xfe\x00\x00'
BOM_UTF32_BE = b'\x00\x00\xfe\xff'
if sys.byteorder == 'little':
    BOM = BOM_UTF16 = BOM_UTF16_LE
    BOM_UTF32 = BOM_UTF32_LE
else:
    BOM = BOM_UTF16 = BOM_UTF16_BE
    BOM_UTF32 = BOM_UTF32_BE
BOM32_LE = BOM_UTF16_LE
BOM32_BE = BOM_UTF16_BE
BOM64_LE = BOM_UTF32_LE
BOM64_BE = BOM_UTF32_BE

class CodecInfo(tuple):
    _is_text_encoding = True

    def __new__(cls, encode, decode, streamreader=None, streamwriter=None, incrementalencoder=None, incrementaldecoder=None, name=None, *, _is_text_encoding=None):
        self = tuple.__new__(cls, (encode, decode, streamreader, streamwriter))
        self.name = name
        self.encode = encode
        self.decode = decode
        self.incrementalencoder = incrementalencoder
        self.incrementaldecoder = incrementaldecoder
        self.streamwriter = streamwriter
        self.streamreader = streamreader
        if _is_text_encoding is not None:
            self._is_text_encoding = _is_text_encoding
        return self

    def __repr__(self):
        return '<%s.%s object for encoding %s at %#x>' % (self.__class__.__module__, self.__class__.__qualname__, self.name, id(self))

    def __getnewargs__(self):
        return tuple(self)

class Codec:

    def encode(self, input, errors='strict'):
        raise NotImplementedError

    def decode(self, input, errors='strict'):
        raise NotImplementedError

class IncrementalEncoder(object):

    def __init__(self, errors='strict'):
        self.errors = errors
        self.buffer = ''

    def encode(self, input, final=False):
        raise NotImplementedError

    def reset(self):
        pass

    def getstate(self):
        return 0

    def setstate(self, state):
        pass

class BufferedIncrementalEncoder(IncrementalEncoder):

    def __init__(self, errors='strict'):
        IncrementalEncoder.__init__(self, errors)
        self.buffer = ''

    def _buffer_encode(self, input, errors, final):
        raise NotImplementedError

    def encode(self, input, final=False):
        data = self.buffer + input
        result, consumed = self._buffer_encode(data, self.errors, final)
        self.buffer = data[consumed:]
        return result

    def reset(self):
        IncrementalEncoder.reset(self)
        self.buffer = ''

    def getstate(self):
        return self.buffer or 0

    def setstate(self, state):
        self.buffer = state or ''

class IncrementalDecoder(object):

    def __init__(self, errors='strict'):
        self.errors = errors

    def decode(self, input, final=False):
        raise NotImplementedError

    def reset(self):
        pass

    def getstate(self):
        return (b'', 0)

    def setstate(self, state):
        pass

class BufferedIncrementalDecoder(IncrementalDecoder):

    def __init__(self, errors='strict'):
        IncrementalDecoder.__init__(self, errors)
        self.buffer = b''

    def _buffer_decode(self, input, errors, final):
        raise NotImplementedError

    def decode(self, input, final=False):
        data = self.buffer + input
        result, consumed = self._buffer_decode(data, self.errors, final)
        self.buffer = data[consumed:]
        return result

    def reset(self):
        IncrementalDecoder.reset(self)
        self.buffer = b''

    def getstate(self):
        return (self.buffer, 0)

    def setstate(self, state):
        self.buffer = state[0]

class StreamWriter(Codec):

    def __init__(self, stream, errors='strict'):
        self.stream = stream
        self.errors = errors

    def write(self, object):
        data, consumed = self.encode(object, self.errors)
        self.stream.write(data)

    def writelines(self, list):
        self.write(''.join(list))

    def reset(self):
        pass

    def __getattr__(self, name, getattr=getattr):
        return getattr(self.stream, name)

    def __enter__(self):
        return self

    def __exit__(self, type, value, tb):
        self.stream.close()

class StreamReader(Codec):

    def __init__(self, stream, errors='strict'):
        self.stream = stream
        self.errors = errors

    def read(self, size=-1, chars=-1, firstline=False):
        data = self.stream.read() if size < 0 else self.stream.read(size)
        return self.decode(data, self.errors)[0]

    def __getattr__(self, name, getattr=getattr):
        return getattr(self.stream, name)

    def __enter__(self):
        return self

    def __exit__(self, type, value, tb):
        self.stream.close()

def _utf_8_incomplete(data):
    n = len(data)
    i = n - 1
    while i >= 0 and n - i <= 3 and data[i] & 192 == 128:
        i -= 1
    if i < 0 or n - i > 4:
        return n
    lead = data[i]
    if lead >= 240 and lead <= 244:
        need = 4
    elif lead >= 224:
        need = 3
    elif lead >= 194 and lead < 224:
        need = 2
    else:
        return n
    if n - i < need:
        return i
    return n

def utf_8_decode(data, errors='strict', final=False):
    data = bytes(data)
    consumed = len(data) if final else _utf_8_incomplete(data)
    return (data[:consumed].decode('utf-8', errors), consumed)

def utf_8_encode(input, errors='strict'):
    return (input.encode('utf-8', errors), len(input))

def _stateless(name):

    def encode(input, errors='strict'):
        return (input.encode(name, errors), len(input))

    def decode(input, errors='strict'):
        input = bytes(input)
        return (input.decode(name, errors), len(input))
    return (encode, decode)

class _Utf8IncrementalEncoder(IncrementalEncoder):

    def encode(self, input, final=False):
        return input.encode('utf-8', self.errors)

class _Utf8IncrementalDecoder(BufferedIncrementalDecoder):

    def _buffer_decode(self, input, errors, final):
        return utf_8_decode(input, errors, final)

def _make_incremental(name):

    class Encoder(IncrementalEncoder):

        def encode(self, input, final=False):
            return input.encode(name, self.errors)

    class Decoder(IncrementalDecoder):

        def decode(self, input, final=False):
            return bytes(input).decode(name, self.errors)
    Encoder.__name__ = Encoder.__qualname__ = 'IncrementalEncoder'
    Decoder.__name__ = Decoder.__qualname__ = 'IncrementalDecoder'
    return (Encoder, Decoder)
_codecs = {}

def _builtin_codecs():
    _codecs['utf-8'] = CodecInfo(utf_8_encode, utf_8_decode, incrementalencoder=_Utf8IncrementalEncoder, incrementaldecoder=_Utf8IncrementalDecoder, name='utf-8')
    for name, codec_name in (('ascii', 'ascii'), ('latin-1', 'iso8859-1')):
        encode, decode = _stateless(name)
        encoder, decoder = _make_incremental(name)
        _codecs[codec_name] = CodecInfo(encode, decode, incrementalencoder=encoder, incrementaldecoder=decoder, name=codec_name)
_builtin_codecs()
_aliases = {'utf_8': 'utf-8', 'utf8': 'utf-8', 'u8': 'utf-8', 'utf': 'utf-8', 'cp65001': 'utf-8', 'utf8_ucs2': 'utf-8', 'utf8_ucs4': 'utf-8', 'ascii': 'ascii', 'us_ascii': 'ascii', '646': 'ascii', 'ansi_x3.4_1968': 'ascii', 'ansi_x3_4_1968': 'ascii', 'ansi_x3.4_1986': 'ascii', 'cp367': 'ascii', 'csascii': 'ascii', 'ibm367': 'ascii', 'iso646_us': 'ascii', 'iso_646.irv_1991': 'ascii', 'iso_ir_6': 'ascii', 'us': 'ascii', 'latin_1': 'iso8859-1', 'latin1': 'iso8859-1', 'latin': 'iso8859-1', 'l1': 'iso8859-1', 'iso8859_1': 'iso8859-1', 'iso_8859_1': 'iso8859-1', 'iso_8859_1_1987': 'iso8859-1', '8859': 'iso8859-1', 'cp819': 'iso8859-1', 'ibm819': 'iso8859-1', 'iso_ir_100': 'iso8859-1', 'csisolatin1': 'iso8859-1'}
_search_functions = []

def _normalize(encoding):
    return encoding.lower().replace('-', '_').replace(' ', '_')

def register(search_function):
    if not callable(search_function):
        raise TypeError('argument must be callable')
    _search_functions.append(search_function)

def unregister(search_function):
    if search_function in _search_functions:
        _search_functions.remove(search_function)

def lookup(encoding):
    if not isinstance(encoding, str):
        raise TypeError(f'lookup() argument must be str, not {type(encoding).__name__}')
    key = _normalize(encoding)
    name = _aliases.get(key)
    if name is not None:
        return _codecs[name]
    for search in _search_functions:
        result = search(key)
        if result is not None:
            if not isinstance(result, CodecInfo):
                raise TypeError('codec search functions must return 4-tuples')
            return result
    raise LookupError(f'unknown encoding: {encoding}')

def encode(obj, encoding='utf-8', errors='strict'):
    return lookup(encoding).encode(obj, errors)[0]

def decode(obj, encoding='utf-8', errors='strict'):
    return lookup(encoding).decode(obj, errors)[0]

def getencoder(encoding):
    return lookup(encoding).encode

def getdecoder(encoding):
    return lookup(encoding).decode

def getincrementalencoder(encoding):
    encoder = lookup(encoding).incrementalencoder
    if encoder is None:
        raise LookupError(encoding)
    return encoder

def getincrementaldecoder(encoding):
    decoder = lookup(encoding).incrementaldecoder
    if decoder is None:
        raise LookupError(encoding)
    return decoder

def getreader(encoding):
    return lookup(encoding).streamreader

def getwriter(encoding):
    return lookup(encoding).streamwriter

def iterencode(iterator, encoding, errors='strict', **kwargs):
    encoder = getincrementalencoder(encoding)(errors, **kwargs)
    for input in iterator:
        output = encoder.encode(input)
        if output:
            yield output
    output = encoder.encode('', True)
    if output:
        yield output

def iterdecode(iterator, encoding, errors='strict', **kwargs):
    decoder = getincrementaldecoder(encoding)(errors, **kwargs)
    for input in iterator:
        output = decoder.decode(input)
        if output:
            yield output
    output = decoder.decode(b'', True)
    if output:
        yield output

def strict_errors(exception):
    raise exception

def ignore_errors(exception):
    if isinstance(exception, (UnicodeEncodeError, UnicodeDecodeError)):
        return ('', exception.end)
    raise TypeError(f"don't know how to handle {type(exception).__name__} in error callback")

def replace_errors(exception):
    if isinstance(exception, UnicodeEncodeError):
        return ('?' * (exception.end - exception.start), exception.end)
    if isinstance(exception, UnicodeDecodeError):
        return ('�', exception.end)
    raise TypeError(f"don't know how to handle {type(exception).__name__} in error callback")

def backslashreplace_errors(exception):
    if isinstance(exception, UnicodeEncodeError):
        text = exception.object[exception.start:exception.end]
        return (''.join((f'\\x{ord(c):02x}' if ord(c) < 256 else f'\\u{ord(c):04x}' if ord(c) < 65536 else f'\\U{ord(c):08x}' for c in text)), exception.end)
    if isinstance(exception, UnicodeDecodeError):
        data = exception.object[exception.start:exception.end]
        return (''.join((f'\\x{b:02x}' for b in data)), exception.end)
    raise TypeError(f"don't know how to handle {type(exception).__name__} in error callback")

def xmlcharrefreplace_errors(exception):
    if isinstance(exception, UnicodeEncodeError):
        text = exception.object[exception.start:exception.end]
        return (''.join((f'&#{ord(c)};' for c in text)), exception.end)
    raise TypeError(f"don't know how to handle {type(exception).__name__} in error callback")

def namereplace_errors(exception):
    raise TypeError(f"don't know how to handle {type(exception).__name__} in error callback")
_error_handlers = {'strict': strict_errors, 'ignore': ignore_errors, 'replace': replace_errors, 'backslashreplace': backslashreplace_errors, 'xmlcharrefreplace': xmlcharrefreplace_errors, 'namereplace': namereplace_errors, 'surrogateescape': None, 'surrogatepass': None}

def register_error(name, error_handler):
    if not callable(error_handler):
        raise TypeError('handler must be callable')
    _error_handlers[name] = error_handler

def lookup_error(name):
    if not isinstance(name, str):
        raise TypeError(f'lookup_error() argument must be str, not {type(name).__name__}')
    try:
        handler = _error_handlers[name]
    except KeyError:
        raise LookupError(f'unknown error handler name {name!r}') from None
    if handler is None:
        raise LookupError(f'unknown error handler name {name!r}')
    return handler

def open(filename, mode='r', encoding=None, errors='strict', buffering=-1):
    import builtins
    if encoding is not None and 'b' not in mode:
        mode = mode + 'b'
    file = builtins.open(filename, mode, buffering)
    if encoding is None:
        return file
    import io
    return io.TextIOWrapper(file, encoding, errors)

def EncodedFile(file, data_encoding, file_encoding=None, errors='strict'):
    raise NotImplementedError('codecs.EncodedFile is not supported')
)PY";

}  // namespace rvm
}  // namespace lython
