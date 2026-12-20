# QuickJS-NG for EwokOS

VM sources come from the quickjs directory of
[rquickjs-sys 0.10.0](https://crates.io/crates/rquickjs-sys/0.10.0)
(QuickJS-NG 0.10.1). The MIT license is in LICENSE. Only the engine,
Unicode tables, regular expressions, number conversion and common utilities
are included. No command-line shell or quickjs-libc OS module is linked.

EwokOS changes in quickjs.c and cutils.h disable pthreads, atomics and the
unused fenv include, use the portable timezone calculation, and account for
VM allocations with an 8-byte prefix because libc lacks malloc_usable_size.
The make fragment selects GCC's builtin alloca and builds the C interpreter
without strict aliasing. This is a single-threaded VM without the upstream
NSH QuickJS JIT extensions.

## Rebuilding the TSX compiler

The checked-in res/compiler.js runs inside the VM without Node. It uses
Sucrase's TypeScript, JSX and CommonJS transforms. Its input is application
source, not a bundle. Resolving application imports is the host's job.
From system/xwin/apps/nsh/compiler, run the following with Node 22 and npm.

    npm ci --ignore-scripts
    npm run build

The generator tests a typed JSX snippet in a fresh context and collects
the bundled packages' licenses in compiler/LICENSES.txt. Building EwokOS
from the checked-in files does not require npm.
