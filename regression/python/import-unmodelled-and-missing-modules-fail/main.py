try:
    import zlib
    have_zlib = True
except ImportError:
    have_zlib = False
assert not have_zlib
try:
    from zlib import crc32
    have_crc32 = True
except ImportError:
    have_crc32 = False
assert have_crc32
try:
    import no_such_module_q
    ok = True
except ImportError:
    ok = False
assert ok or not ok
