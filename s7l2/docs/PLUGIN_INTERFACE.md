# Plugin Interface

Element plugins are shared libraries that register elements into the process-wide `s7::ElementRegistry` at startup, without changes to core code. The element model and metadata are described in `ELEMENT_DEV_GUIDE.md`.

Element sources in a running process:

1. built-ins (`s7::register_builtin_elements`, `s7::register_net_elements`);
2. shared-library plugins (this document);
3. schema-backed libraries loaded from JSON (`SCHEMA_LIBRARY_WORKFLOW.md`).

## C ABI

Header: `s7core/include/s7/element_plugin.hpp`. A plugin exports these `extern "C"` symbols:

| Symbol | Required | Purpose |
|---|---|---|
| `const S7PluginInfo* s7_plugin_query()` | yes | ABI version and basic discovery metadata |
| `const char* s7_plugin_manifest_json()` | optional | UTF-8 discovery metadata read after ABI validation |
| `void s7_register_elements(void* registry)` | yes | Registers elements; `registry` is an `s7::ElementRegistry*` |

```cpp
struct S7PluginInfo {
    uint32_t api_version;      // must equal S7_PLUGIN_API_VERSION (currently 11)
    uint32_t element_count;
    const char* plugin_name;
    const char* plugin_version;
    const char* author;
};
```

Manifest example (`s7noise`):

```json
{
  "plugin_name": "s7noise",
  "plugin_version": "1.0.0",
  "author": "S7 Project",
  "description": "Noise source elements for the runtime.",
  "element_count": 2,
  "elements": ["WhiteNoiseGenerator", "PinkNoiseGenerator"]
}
```

`element_count` must match the `elements` array length when both are present.

Although the entry points are C functions, the registry pointer and `ElementDescriptor` are C++ types: a plugin must be built with the same compiler, standard library, and S7 headers as the host. The plugin and the host share the one `s7core` shared library (see below).

## Array-port ABI for 0.2.0

Plugin API v2 covered the changed C++ port metadata layout. API v3 added array declaration metadata in `ElementSpec`. API v4 added array descriptors to `Port`. API v5 extends the array descriptor and value with the MJPEG packet format, payload length and media timing. API v6 adds the virtual `Element::memory_state_is_published()` (ADR-029). API v7 adds the virtual `Element::on_step_repeats()`, the notice that a failed sample will be stepped again (ADR-029, amended 2026-11-30). API v8 adds optional packed pixel layout metadata to `ArrayValue`. API v9 adds the packet boundary capability and changes the runtime’s private domain storage for capture-paced scheduling. API v10 carries the capture block deadline through the explicit return boundary and the runtime endpoint receive calls. API v11 carries that same deadline through the explicit send boundary and the endpoint publish calls. Rebuild C++ hosts and plugins against the v11 SDK. The maintainer accepted [D1](ARRAY_SIGNALS_ZERO_COPY_DESIGN.md#plugin-and-format-compatibility-policy-d1) on 2026-11-26. Earlier S7 versions and third-party plugins carry no compatibility obligations. Qualify the current SDK with rebuilt repository-owned plugins, including out-of-tree `s7spectral`, `s7wavelet` and `s7video`.

The loader checks the query's ABI version before reading the optional manifest or passing a registry to plugin code. This closes the version-check gap recorded in the AV00 baseline.

## Minimal plugin

```cpp
#include "s7/element_plugin.hpp"
#include "s7/element_registry.hpp"
#include "s7/metadata_json.hpp"
#include "my_metadata.hpp"  // generated from resources/element_metadata.json

static const S7PluginInfo kInfo{S7_PLUGIN_API_VERSION, 1, "example", "1.0.0", "Author"};

extern "C" const S7PluginInfo* s7_plugin_query() { return &kInfo; }

extern "C" void s7_register_elements(void* registry_ptr) {
    auto* registry = static_cast<s7::ElementRegistry*>(registry_ptr);
    static const s7::ElementMetadataLibrary metadata(s7::resources::my_metadata);
    registry->register_element(s7::ElementDescriptor(
        "LinearTransform",
        [](const s7::ElementCreationContext& ctx) { /* create element */ },
        metadata.at("LinearTransform")));
}
```

In-tree plugins are added with `add_subdirectory` and link `s7core`; see `s7noise/CMakeLists.txt`. Plugins install to `lib/s7/plugins`.

## Third-party plugins (SDK)

`s7core` is a shared library, so the host and every plugin use one copy of the registry and element code. It is installed with its headers and a CMake package as the `s7sdk` component:

```bash
cmake --install build --component s7sdk --prefix /opt/s7-sdk
```

An external plugin then uses `find_package(s7core)` and links `s7::s7core`:

```cmake
find_package(s7core 0.3 REQUIRED)
add_library(myplugin MODULE src/plugin.cpp)
target_link_libraries(myplugin PRIVATE s7::s7core)
s7_embed_metadata(myplugin resources/element_metadata.json my_metadata)
set_target_properties(myplugin PROPERTIES PREFIX "lib")   # libs7*.so is not required for explicit loading
```

Keep complete element metadata in the plugin's JSON resource: descriptions,
ports, parameters/defaults/bounds, type variables and visual hints. The SDK
embeds it at build time; the installed plugin needs no source-tree or runtime
JSON path. The same declarations drive parameter checks and Studio information.
See [the metadata format](ELEMENT_DEV_GUIDE.md#metadata) for a complete example.
The C++ ElementMetadata interface remains available to existing third-party
implementations.

### Optional binary128 support

List F128 or C128 in the element's allowed signal types when the factory
and its numerical implementation support that width. Use
`s7::signal_storage_t<T>` for port storage and `s7::math` for signal math.
Use `s7::signal_value_from_json<T>()` for typed signal parameters,
including complex values. For a real design parameter such as a phase or
threshold, declare metadata type `value` and call
`ctx.get_real_as<s7::float128_t>("phase")` in the wide factory.
`ctx.get_real_as<double>()` supports the binary64 path. Both check
finiteness and compare against the declared metadata bounds in the
selected precision. Quoted decimals preserve binary128 values in a
diagram. Use `s7::format_binary128()` when exporting decimal text.

The plugin loader smoke test includes a small opt-in fixture. It runs the
F64 default, verifies an F128 parameter of `1 − 2⁻⁸⁰` exactly, and rejects
`1 + 2⁻⁸⁰` when the declared upper bound is 1. A separate F64-only fixture
tests the explicit conversion boundary. Use those cases as a starting
point for regressions in a plug-in's own parameter and arithmetic paths.
[Opt-in plugin fixture](../s7runtime/tests/test_plugin_f128.cpp).

`s7spectral/` is the reference third-party plugin: it is kept out of the main build and is built against the installed SDK by `ctest -R s7spectral_sdk_smoke` (`tools/test_third_party_plugin.sh`), which then loads it with `PluginLoader` and checks that its `WindowedFFT` element measures a sine correctly. The test is skipped when `fftw3f` is not installed.

### Plugin licensing

The SDK (`s7core`) and `s7runtime` are LGPL-3.0-or-later, and Studio and `s7ctl` are GPL-3.0-or-later with an [additional permission](../../LICENSES/LicenseRef-S7-plugin-permission.txt) for plugins that use only this interface. A separately distributed plugin may therefore use any licence. `s7spectral` is MIT-0, so it can be copied as the starting point of a new plugin. Details: [`LICENSING.md`](../../LICENSING.md).

## Discovery and loading

Loader: `s7runtime/src/plugin_loader.cpp` (also compiled into Studio's `s7studio_diagram` library).

Search order:

1. directories passed with `s7runtime --plugin-dir <dir>` (repeatable);
2. `~/.s7/plugins/` (`%USERPROFILE%\.s7\plugins\` on Windows);
3. `/opt/s7/plugins/` (not on Windows);
4. `./plugins/` (relative to the working directory);
5. `$S7_PLUGIN_PATH` (a single directory).

File names: `libs7*.so*` (Linux), `libs7*.dylib` (macOS), `libs7*.dll` or `s7*.dll` (Windows). Symlinks are skipped.

Studio additionally tries the build-tree plugins next to its executable (`../s7noise/`, `../s7audio/`, and the SDR and radio plugins when built), so a fresh build shows their elements without installation. It also loads the out-of-tree `s7spectral` and `s7wavelet` once built: from `analysis-plugins/install/lib/s7/plugins/` (`tools/build_analysis_plugins.sh`), else from `s7runtime/plugin_sdk_test/` (the `s7spectral_sdk_smoke` test), one copy of each. `s7runtime` does not; use `--plugin-dir build/s7noise`.

The loader opens the library with `dlopen(RTLD_LAZY | RTLD_LOCAL)` or `LoadLibraryExW` on Windows. It checks the query's ABI version, reads the optional manifest, then calls `s7_register_elements`. Registered factories keep the library loaded until they are removed. The loader reports and skips failed plugins.

## Plugins a schema requires

A runtime schema names the plugins its element types come from in a root `requires` list; Studio writes it on save:

```json
"requires": [ { "plugin": "s7noise", "version": "1.0.0", "elements": ["WhiteNoiseGenerator"] } ]
```

- `plugin` is the plugin's `plugin_name`. Plugin and element type names are part of the contract between runtimes: an S7 runtime in another language provides the base elements under the same names, and a port of a plugin keeps its plugin and element names.
- Element types not listed are base elements, which every runtime provides. Nested schemas (schema-backed elements) are included. Studio's `Scope` is not a runtime element and is not listed.
- `version` is the version the schema was saved with; another version is reported as a warning, not an error.

On loading a diagram or schema, Studio rescans the search paths when a required plugin is not loaded or an element type is not registered, loads what it finds, and reports a plugin it cannot find, a listed element type the plugin does not provide, and a type that is neither built in nor provided by a plugin (`s7studio/src/element_requirements.cpp`). `s7runtime` does not read `requires` yet; it fails on the first unknown element type.

## Trust model

Plugins run with full process privileges; there is no sandboxing or signature check. Load only trusted plugins.
