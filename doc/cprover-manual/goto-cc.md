[CPROVER Manual TOC](../)

## Integration into Build Systems with goto-cc

Existing software projects usually do not come in a single source file
that may simply be passed to a model checker. Rather, they come in a
multitude of source files in different directories and refer to external
libraries and system-wide options. A *build system* then collects the
configuration options from the system and compiles the software
according to build rules.

The most prevalent build tool on Unix-based systems is the
`make` utility. This tool uses build rules given in a *Makefile* that
comes with the software sources. Running software verification tools on
projects like these is greatly simplified by a compiler that first
collects all the necessary models into a single model file.
[goto-cc](http://www.cprover.org/goto-cc/) is such a model file
extractor, which can seamlessly replace `gcc` and `cl.exe` in Makefiles.
The normal build system for the project may be used to build the
software, but the outcome will be a model file with suitable detail for
verification, as opposed to a flat executable program. Note that goto-cc
comes in different variants depending on the compilation environment:

### Variants of goto-cc

The goto-cc utility comes in several variants, summarised in the
following table.

Executable    | Environment                                                             | Preprocessor
--------------|-------------------------------------------------------------------------|-------
  goto-cc     | [gcc](http://gcc.gnu.org/) (control-flow graph only)                    | gcc -E
  goto-gcc    | [gcc](http://gcc.gnu.org/) ("hybrid" executable)                        | gcc -E
  goto-g++    | [g++](http://gcc.gnu.org/) ("hybrid" executable)                        | g++ -E
  goto-armcc  | [ARM RVDS](http://arm.com/products/tools/software-tools/rvds/index.php) | armcc -E
  goto-cl     | [Visual Studio](http://www.microsoft.com/visualstudio/)                 | cl /E
  goto-cw     | [Freescale CodeWarrior](http://www.freescale.com/webapp/sps/site/homepage.jsp?code=CW_HOME) | mwcceppc

The primary difference between the variants is the preprocessor called.
Furthermore, the language recognized varies slightly. The variants can
be obtained by simply renaming the goto-cc executable. On Linux/MacOS,
the variants can be obtained by creating a symbolic link.

The "hybrid" executables contain both the control-flow graph for
verification purposes and the usual, executable machine code.

The hybrid variants goto-gcc, goto-ld and goto-as print exactly what the
native gcc, ld and as print when asked for `--version`, `--help` or `-v`,
as configure scripts parse this output (for example, to determine the
version of the linker). Run `goto-cc --version` or `goto-cc --help` to see
goto-cc's own version and options.

As `g++` does, `goto-g++` compiles files named `*.c` as C++ and files
named `*.i` as preprocessed C++, unless `-x` gives their language. The same
holds for any variant whose native compiler (`--native-compiler`) has a name
containing `++`, such as `goto-gcc --native-compiler g++`.

When the native linker rather than goto-cc links hybrid object files, for
example because a build invokes `ld` directly, the `goto-cc` section of the
output holds the control-flow graphs of all the object files, one after
another. CBMC and the other tools then read and link all of them, as goto-cc
would have done, and warn that they did so. As goto-cc did not link such an
executable, it has no entry point: use, for example, `cbmc --function main`.

### Example: Building wu-ftpd

This example assumes a Unix-like machine.

1.  Download the sources of wu-ftpd from
    [here](ftp://ftp.wu-ftpd.org/pub/wu-ftpd/wu-ftpd-current.tar.gz).

2.  Unpack the sources by running

        tar xfz wu-ftpd-current.tar.gz

3.  Change to the source directory, for example by entering,

        cd wu-ftpd-2.6.2

4.  Configure the project for verification by running:

        ./configure YACC=byacc CC=goto-cc --host=none-none-none

5.  Build the project by running `make`. This creates multiple model
    files in the `src` directory. Among them is a model for the main
    executable `ftpd`.

6.  Run a model-checker, for example CBMC, on the model file:

        cbmc src/ftpd

    CBMC automatically recognizes that the file is a goto binary.

### Important Notes

More elaborate build or configuration scripts often make use of features
of the compiler or the system library to detect configuration options
automatically, for example, in a `configure` script. Replacing `gcc` by goto-cc
at this stage may confuse the script, or detect incorrect options. For
example, missing library functions do not cause goto-cc to throw an
error (only to issue a warning). Because of this, configuration scripts
sometimes falsely assume the availability of a system function or
library.

In the case of this or similar problems, it is more advisable to
configure the project using the normal routine, and replacing the
compiler setting manually in the generated Makefiles, for example, by replacing
lines like `CC=gcc` by `CC=goto-cc`.

A helpful command that accomplishes this task successfully for many
projects is:

```plaintext
for i in `find . -name Makefile`; do
  sed -e 's/^\(\s*CC[ \t]*=\)\(.*$\)/\1goto-cc/g' -i $i
done
```

goto-cc honours the `-fms-extensions` flag: when given, it accepts an
anonymous member that is a *tagged* struct or union (a Microsoft/GCC
extension used, for instance, throughout the Linux kernel), injecting that
member's fields into the enclosing struct and accounting for its size.
Without the flag such a member is ignored, matching the default gcc and
Clang behaviour.

On Linux and BSD, the hybrid variants goto-gcc, goto-ld and goto-as use
`objcopy` to add the goto program as a section named `goto-cc` to the object
file, library or executable that the native tool produced. This requires an
ELF file with section headers. If the native tool produced a file of another
format (for example, with ld's `--oformat binary` or `--oformat srec`, or an
EFI executable) or an ELF file without section headers (ld's `-z
nosectionheader`), goto-cc leaves that file unchanged, so that it contains no
goto program, and prints a warning (shown with `-Wall` or `--verbosity 2`).

Here are additional examples on how to use goto-cc:

-   \ref man_goto-cc-linux "Linux Kernel"
-   \ref man_goto-cc-apache "Apache HTTPD"

A description of how to integrate goto-cc into Microsoft's Visual Studio
is \ref man_instrumentation-vs "here".

### Linking Libraries

Some software projects come with their own libraries. Also, the goal may
be to analyze a library by itself. For this purpose it is possible to
use goto-cc to link multiple model files into a library of model files.
An object file can then be linked against this model library. For this
purpose, goto-cc also features a linker mode.

To enable this linker mode, create a link to the goto-cc binary by the
name of goto-ld (Linux and Mac) or copy the goto-cc binary to
goto-link.exe (Windows). The goto-ld tool can now be used as a seamless
replacement for the `ld` tool present on most Unix (-based) systems and
for the `link` tool on Windows.

The default linker may need to be replaced by `goto-ld` or
`goto-link.exe` in the build script, which can be achieved in much the
same way as replacing the compiler.

goto-cc, goto-gcc and goto-ld link archives (`.a` files, given as input
files or found via `-l`) as the GNU linker does: the goto program of an
archive member is linked only if the member defines a function or
object that is undefined at the point at which the archive is
processed. Inputs are processed in command-line order; an archive is
searched repeatedly until no further member is needed, and the archives
between `--start-group` and `--end-group` are searched repeatedly as a
whole. When linking an executable, `main` (or the function given with
`--function`) counts as undefined, and so does each symbol given with
`-u`. `--whole-archive` links all members of the archives that follow,
up to `--no-whole-archive`; goto-cc and goto-gcc accept these linker
options after `-Wl,` or `-Xlinker`, as gcc does. For example, the goto
program of a shared library built from a convenience archive contains
all of the archive with

```plaintext
goto-gcc -shared -o libfoo.so -Wl,--whole-archive libfoo.a -Wl,--no-whole-archive
```

but none of it without `--whole-archive` (as the native library). If
there is no input other than archives, goto-cc (but not goto-gcc and
goto-ld, which match the native linker) links all their members, so
that `goto-cc -o libfoo.gb libfoo.a` produces the goto program of the
whole library.

As with the GNU linker, an input file or a library found via `-l` that is
a linker script rather than an object file or archive (for example,
glibc's `libc.so` and `libm.a`) stands for the files that the script's
`INPUT` and `GROUP` commands name; goto-cc links the goto programs of
those. A relative file name in such a script is searched for in the
directory of the script, then in the current directory, then in the
library search path (`-L`). The archives named in a `GROUP` command are
searched repeatedly, as those between `--start-group` and `--end-group`
are. A `lib<name>.so` that is a linker script takes precedence over
`lib<name>.a` in the same directory, as a shared library does.

### Shared Libraries

When goto-cc links an executable or a shared library against a shared
library that carries a goto program, it does not copy that goto program
into its output. Instead, as the native linker does with `DT_NEEDED`
entries, the output records a reference to the shared library: its path
relative to the directory of the output and its absolute path, both after
resolving symbolic links. A shared library is a goto binary that is an ELF
shared object (as `goto-gcc -shared` builds), or whose file name ends in
`.so`, `.so.<version>` or `.dylib` (as `goto-cc -shared -o libfoo.so`
builds). As with `ld`, `-lfoo` picks `libfoo.so` over `libfoo.a` in the
same directory, unless `-static` is given; a `libfoo.so` without a goto
program does not take precedence over an archive with goto programs.
When selecting the archive members to link (see above), the functions and
objects that such a shared library defines count as defined for the
archives that follow it on the command line, as with the native linker.

For example,

```plaintext
goto-gcc -fPIC -shared -o liba.so a.c
goto-gcc -fPIC -shared -o libb.so b.c -L. -la
goto-gcc -o main main.c -L. -lb -la
```

yields a `libb.so` that only contains the functions of `b.c`, and a `main`
that only contains those of `main.c`. When `cbmc`, `goto-analyzer`,
`goto-instrument`, `goto-diff`, `goto-harness`, `goto-synthesizer` or
`memory-analyzer` read `main`, they load `libb.so` and `liba.so` and link
their goto programs into the program, so that `cbmc main` analyses the
whole program; `goto-inspect` shows a goto binary by itself. The tools
load the libraries that a library records, too, breadth first and each
library once, and initialise the libraries' static objects and run their
constructors. If the executable does not define `main` but a library does,
they generate the entry point. Definitions that come first take precedence,
as with the dynamic linker's symbol interposition: the executable's
definition of a function replaces the library's, also for calls from within
the library. Linking with `-Bsymbolic`, hidden symbol visibility, version
scripts and symbol versioning (`.symver`) are not modelled.

The analysis tools look for each library in the directories given with
`--shared-library-path` (by file name), then at its path relative to the
goto binary that records it (so that a whole build tree can be moved), and
then at its absolute path. A library that is not found is reported, and
its functions have no body. As the libraries are loaded at analysis time,
the analysis uses the libraries as they are then, like the dynamic linker
at run time, not as they were when the executable was linked.

The options of the analysis tools are:

- `--no-load-shared-libraries`: analyse the goto binary without the shared
  libraries it records, for example to analyse a single library or
  executable by itself. Calls to library functions then have no body.
- `--shared-library-path dir`: search `dir` first (can be repeated).

`goto-instrument in out`, `goto-harness` and `goto-synthesizer` write the
whole program, with the shared libraries linked in. With
`--no-load-shared-libraries`, they keep the record, and make its relative
paths relative to the directory of the file they write.

To make goto-cc copy the goto programs of the shared libraries into its
output, as earlier versions of goto-cc did, pass `--embed-shared-libraries`
to goto-cc (or goto-gcc, goto-ld). The output then contains the goto
programs of all shared libraries it depends on, also those recorded by the
libraries it is linked against, and works without them.

## Architectural Settings

The behavior of a C/C++ program depends on a number of parameters that
are specific to the architecture the program was compiled for. The three
most important architectural parameters are:

-   The width of the various scalar types; for example, compare the value of
    `sizeof(long int)` on various machines.
-   The width of pointers; for example, compare the value of `sizeof(int *)` on
    various machines.
-   The [endianness](http://en.wikipedia.org/wiki/Endianness) of
    the architecture.

In general, the CPROVER tools attempt to adopt the settings of the
particular architecture the tool itself was compiled for. For example,
when running a 64-bit binary of CBMC on Linux, the program will be
processed assuming that `sizeof(long int)==8`.

As a consequence of these architectural parameters, you may observe
different verification results for an identical program when running
CBMC on different machines. In order to get consistent results, or when
aiming at validating a program written for a different platform, the
following command-line arguments can be passed to the CPROVER tools:

-   The word-width can be set with `--16`, `--32`, `--64`.
-   The endianness can be defined with `--little-endian` and
    `--big-endian`.

When using a goto binary, CBMC and the other tools read the
configuration from the binary. The setting when running goto-cc is
the one that matters; the option given to the model checker is ignored
in this case.

In order to see the effect of the options `--16`, `--32` and `--64`,
pass the following program to CBMC:

```C
#include <stdio.h>
#include <assert.h>

int main() {
  printf("sizeof(long int): %d\n", (int)sizeof(long int));
  printf("sizeof(int *): %d\n", (int)sizeof(int *));
  assert(0);
}
```

The counterexample trace contains the strings printed by the `printf`
command.

The effects of endianness are more subtle. Try the following program
with `--big-endian` and `--little-endian`:

```C
#include <stdio.h>
#include <assert.h>

int main() {
  int i=0x01020304;
  char *p=(char *)&i;
  printf("Bytes of i: %d, %d, %d, %d\n", p[0], p[1], p[2], p[3]);
  assert(0);
}
```
