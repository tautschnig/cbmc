#!/usr/bin/env python3
"""Parse one file with fparser2 (Fortran 2008 grammar); exit 0 on success.

Fixed form uses fparser's strict mode, which ignores columns 73-80 as
the compilers do; the relaxed mode treats them as statement text.

Usage: fparser_one.py fixed|free FILE
"""
import sys

from fparser.common.readfortran import FortranFileReader
from fparser.common.sourceinfo import FortranFormat
from fparser.two.parser import ParserFactory
from fparser.two.utils import FortranSyntaxError


def main() -> int:
    form, path = sys.argv[1], sys.argv[2]
    reader = FortranFileReader(path, ignore_comments=True)
    # Force the source form from the suffix, as the compilers do.
    reader.set_format(FortranFormat(form == "free", form != "free"))
    parser = ParserFactory().create(std="f2008")
    try:
        tree = parser(reader)
    except FortranSyntaxError as e:
        print(f"error: FortranSyntaxError {str(e).splitlines()[0][:150]}", file=sys.stderr)
        return 1
    except Exception as e:  # internal errors count as failures
        print(f"error: {type(e).__name__} {str(e)[:150]}", file=sys.stderr)
        return 1
    if tree is None:
        print("error: parser returned no tree", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
