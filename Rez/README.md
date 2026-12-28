Rez Resource Compiler
=====================

A reimplementation of the classic Rez resource compiler.


Known Bugs & Limitations
-----------------

* `$ABCD` alternate syntax for hex numbers is not supported
* hex strings not supported
* Other than in Apple Rez, the preprocessor is case sensitive.

Build dependencies
------------------

`--depfile path` records input files, active preprocessor includes, `$$read`
data, and `--copy`/`--data` inputs for the primary output.

The CMake helpers use depfiles with Ninja/Makefiles on CMake 3.20+, and
Xcode/Visual Studio 2012+ on CMake 3.21+. Other combinations rebuild
resources on every build.
