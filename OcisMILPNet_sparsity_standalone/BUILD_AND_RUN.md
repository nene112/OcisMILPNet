# Build and run

## Requirements

- Windows x64.
- Visual Studio 2019 with the **Desktop development with C++** workload.
- CMake 3.20 or later.
- An MSVC toolchain with C++20 support.
- Node.js 24.x (same major as the Web HD service) and a node-gyp header cache
  (`npx node-gyp install`) if you want the `OcisMILPNet_node` addon.
- The SCIP Optimization Suite 10.0.2 x64 development package. See
  [THIRD_PARTY.md](THIRD_PARTY.md).

Run all commands below from the `OcisMILPNet_sparsity_standalone` directory.

## Prepare SCIP

Place the SCIP development package in the default location:

```text
third_party/scip/
├── include/scip/scip.h
├── lib/libscip.lib
└── bin/*.dll
```

Alternatively, keep SCIP anywhere and pass its location through `SCIP_ROOT`
during CMake configuration.

## Configure and build

Using the default in-project SCIP location:

```powershell
cmake -S . -B build-vs2019 -G "Visual Studio 16 2019" -A x64
cmake --build build-vs2019 --config Release --parallel 4
```

Using an external SCIP installation:

```powershell
cmake -S . -B build-vs2019 -G "Visual Studio 16 2019" -A x64 `
  -DSCIP_ROOT="D:/opt/SCIPOptSuite-10.0.2"
cmake --build build-vs2019 --config Release --parallel 4
```

If the system temporary directory is short on space, use a project-local
temporary directory:

```powershell
New-Item -ItemType Directory -Force _tmp | Out-Null
$env:TEMP = (Resolve-Path _tmp).Path
$env:TMP = $env:TEMP
cmake --build build-vs2019 --config Release --parallel 4
```

Main build artifacts:

```text
build-vs2019/OcisMILPNet_dll/Release/OcisMILPNet.dll
build-vs2019/OcisMILPNet_bin/Release/OcisMILPNet.exe
build-vs2019/OcisMILPNet_dlltest/Release/OcisMILPNet_dlltest.exe
build-vs2019/OcisMILPNet_node/Release/OcisMILPNet.node
```

The generated Visual Studio solution (`build-vs2019/OcisMILPNetSparsityStandalone.sln`)
includes the `OcisMILPNetNode` project when Node.js is on PATH. Pass
`-DOCIS_BUILD_NODE_ADDON=OFF` to skip it. The addon links `OcisMILPNet.dll` and
copies SCIP runtime DLLs next to the `.node`. It is not loaded by `server/main.js`
or the gouqu1 UI until a Koa bridge is added.

```powershell
cmake --build build-vs2019 --config Release --target OcisMILPNetNode
node .\OcisMILPNet_node\test.js --load-only
```

CMake copies the DLLs from `SCIP_RUNTIME_DIR` to each target output directory.
If the runtime DLLs are not under `SCIP_ROOT/bin`, specify their directory
separately:

```powershell
-DSCIP_RUNTIME_DIR="D:/opt/SCIPOptSuite-10.0.2/bin"
```

## Prepare the case

`loadSj(handle, caseDir)` always takes the **HD case directory** — the same
folder gouqu1 / Koa uses (`server/data/<NVCurrentCaseName>`). Do **not** pass
`HDCM.dirpath` from `OCIS_dataConfig.json` (`../../data/dayudu/`); that value is
relative to the original C++ tree. Paths inside the config (`edges_path`,
`input_json_path`, `boundary_flow_path`) are resolved under `caseDir`.

Web host example (dayudu currently open in gouqu1):

```text
E:/code test/web_node_graph/server/data/dayudu/
├── OCIS_dataConfig.json   # selected_model HDCM → boundary_flow_path
├── input/input.json
├── input/waterdemand_td_obs.csv
└── mesh/edges.csv
```

The bundled SJ layout (`data/sj/`) remains the default only when you run the
exe/tests with no argument. Restore it if you still need that fixture:

```text
data/sj/
├── config.dat
├── unit.csv
├── input/
│   ├── input.json
│   ├── sj-unit_need_Q.csv
│   └── action_obs100.csv
├── mesh/
│   └── edges.csv
└── output/
```

## Run

```powershell
# default: standalone data/sj
& .\build-vs2019\OcisMILPNet_bin\Release\OcisMILPNet.exe

# same case as the main HD project
& .\build-vs2019\OcisMILPNet_bin\Release\OcisMILPNet.exe `
  "E:\code test\web_node_graph\server\data\dayudu"
```

A successful run ends with:

```text
Standalone sparsity calculation completed.
```

Results are written to `<caseDir>/output`.

## Test

With complete case data, run:

```powershell
ctest --test-dir build-vs2019 -C Release --output-on-failure
```

The test suite contains the command-line SJ solve, the DLL API smoke test, a
Node addon load check (`standalone_node_load`), and a Node SJ solve
(`standalone_sj_sparsity_node`). Because the public repository does not currently
contain case data, the SJ runtime tests are expected to fail until the contents
of `data/sj` are restored. The Node load-only test does not need case data.

From JavaScript (after a Release build). `caseDir` must be the same path as the
open gouqu1 project (`server/data/<case>`), not `tools/.../data/sj` and not
`HDCM.dirpath`:

```javascript
const path = require('path');
const addon = require('./OcisMILPNet_node');
const caseDir = process.env.OCIS_CASE_DIR
  || path.resolve(__dirname, '../../../../server/data/dayudu');
const handle = addon.create();
if (!addon.loadCase(handle, caseDir)) {
  throw new Error(addon.lastError());
}
const info = JSON.parse(addon.getInfoJson(handle));
const demand = JSON.parse(addon.getDemandJson(handle));
if (typeof addon.setLimits === 'function') {
  addon.setLimits(handle, JSON.stringify({ time: 120 }));
}
const statusBefore = JSON.parse(addon.getStatusJson(handle));
const ok = await addon.solveSparsity(handle);
const statusAfter = JSON.parse(addon.getStatusJson(handle));
const actionJson = addon.getActionJson(handle);
addon.writeOutput(handle);
addon.destroy(handle);
```

`loadSj` remains an alias of `loadCase`. Inspect-only (no SCIP):

`node .\OcisMILPNet_node\test.js --inspect --case "E:\code test\web_node_graph\server\data\dayudu"`
