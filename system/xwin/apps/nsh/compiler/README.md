# Rebuilding the TSX compiler

The checked-in res/compiler.js runs inside the VM without Node. It uses
Sucrase's TypeScript, JSX and CommonJS transforms. Its input is application
source, not a bundle. Resolving application imports is the host's job.
From system/xwin/apps/nsh/compiler, run the following with Node 22 and npm.

    npm ci --ignore-scripts
    npm run build

The generator tests a typed JSX snippet in a fresh context and collects
the bundled packages' licenses in compiler/LICENSES.txt. Building EwokOS
from the checked-in files does not require npm.
