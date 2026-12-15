try:
    import json
    have_json = True
except ImportError:
    have_json = False
assert not have_json
