import {transform} from 'sucrase';
globalThis.compileTSX = src => transform(src, {
    transforms: ['typescript', 'jsx', 'imports'],
    jsxPragma: 'h',
    jsxFragmentPragma: 'Fragment',
    production: true
}).code;
