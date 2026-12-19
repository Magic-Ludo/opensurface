# Component libraries

## openui-default.library.json

The LibrarySpec of the upstream `openuiLibrary`: the output of `openuiLibrary.toSpec()`, not a hand-written copy.
82 components, root `Stack`, property order as upstream.

- Source: https://github.com/thesysdev/openui, `packages/react-ui/src/genui-lib`,
  commit `59610d094a9075381c594b40d3d3753655df537e`.
- Method: esbuild bundles the upstream schemas with the React and component imports replaced by stubs, then Node
  calls `toSpec()`. A stubbed value that reaches zod throws, so no stub can end up in the schema.
- Not generated: `openuiChatLibrary`.

Regenerate (Node 24 was used). The generator runs code from the upstream checkout, so read it first, and work in a
throwaway directory: the script installs nothing in this repository.

```sh
git clone https://github.com/thesysdev/openui /tmp/openui
git -C /tmp/openui checkout 59610d094a9075381c594b40d3d3753655df537e
cp -r libraries/generator /tmp/openui-gen && mkdir /tmp/openui-gen/out
(cd /tmp/openui-gen && npm ci && node gen.mjs /tmp/openui out && node bundle.cjs)
cp /tmp/openui-gen/out/openui-default.library.json libraries/
```

## Using it with the renderer

A host has to tell the core which properties take a `$variable`, and give the library to the surface:

```cpp
openui_fltk::bindSignatureProps(library, spec);  // renderer/fltk/components/bindings.hpp
surface.useLibrary(library);
```

## License of the upstream schemas

The JSON file is derived from OpenUI, under the MIT License:

```
The MIT License (MIT)

Copyright (c) 2011-2024 Thesys Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```
