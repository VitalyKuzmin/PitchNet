# PitchNet Control API (cersoul Dev)

Localhost NDJSON JSON-RPC for agent control of **PitchNet Dev**  
(`PITCHNET_DEV_BUILD=ON` → product `PitchNet Dev`, bundle `com.sessionloops.pitchnet.dev`).

Release identity (`PitchNet`) is **not** built with the Control API by default.

## Build & install (macOS arm64)

```bash
cd vendor/PitchNet
git checkout feature/control-api
cmake --preset pitchnet-dev
cmake --build --preset pitchnet-dev

# Install side-by-side (does not overwrite system PitchNet.vst3)
ditto out/build/pitchnet-dev/PitchNetPlugin_artefacts/RelWithDebInfo/VST3/"PitchNet Dev.vst3" \
  ~/Library/Audio/Plug-Ins/VST3/"PitchNet Dev.vst3"
# optional system copy:
sudo ditto out/build/pitchnet-dev/PitchNetPlugin_artefacts/RelWithDebInfo/VST3/"PitchNet Dev.vst3" \
  /Library/Audio/Plug-Ins/VST3/"PitchNet Dev.vst3"
```

In Ableton Live → Settings → Plug-Ins → **Rescan**. Load **PitchNet Dev**, open the editor, Capture+analyze (or ARA region with notes).

## Discovery

JUCE `userApplicationDataDirectory` on this tree = `~/Library`:

| Path | Role |
|------|------|
| `~/Library/PitchNet/control/instance.json` | Primary / last instance |
| `~/Library/PitchNet/control/instances/<id>.json` | Per-instance |
| `~/Library/PitchNet/control/instances.json` | Registry of live instances |

Always pass `instance_id` when more than one PitchNet Dev is loaded.

## Protocol

TCP `127.0.0.1:<port>`, one JSON object per line request/response.

Request: `{ "id": 1, "method": "...", "params": { ... } }`  
Response: `{ "id": 1, "ok": true, "result": { ... } }` or `"ok": false, "error": { "code", "message" }`

### Methods

| Method | Purpose |
|--------|---------|
| `ping` | Health + hasProject/editor/undo/note_count |
| `get_project` | scale, pitch_center, region keys |
| `list_clips` | Active region (per instance) |
| `get_notes` | Full note list (source/target midi, timing, tools) |
| `get_pitch_curve` | Original + active (+ baked) curves |
| `preview_update_notes` | Dry-run edits (no apply) |
| `update_notes` | Apply edits (single or batch) — one undo |
| `apply_pitch_center` | Existing Pitch Center macro |
| `set_project` | scale_mode / scale_root / pitch_center / ref Hz |
| `undo` / `redo` | History |

### Note edit fields (`update_notes` / preview)

`note_index`, `midi_note` **or** `delta_semitones`, `vibrato`, `pitch_drift`,  
`tilt_left`, `tilt_right`, `smooth_left_frames`, `smooth_right_frames`,  
`formant_shift`, `volume_db`, `sibilant_balance`, `delta_scale`, `delta_offset`.

Batch:

```json
{ "notes": [ { "note_index": 0, "delta_semitones": 1 }, { "note_index": 3, "vibrato": 0.2 } ] }
```

## CLI

```bash
python3 tools/control_api_client.py instances
python3 tools/control_api_client.py ping
python3 tools/control_api_client.py get_notes
python3 tools/control_api_client.py preview_update_notes \
  --params '{"notes":[{"note_index":0,"delta_semitones":1}]}'
python3 tools/control_api_client.py update_notes \
  --params '{"notes":[{"note_index":0,"delta_semitones":1}]}'
python3 tools/control_api_client.py undo
```

## LivePilot MCP tools

Registered in LivePilot (`mcp_server/tools/pitchnet_control.py`):

`pitchnet_list_instances`, `pitchnet_ping`, `pitchnet_get_project`,  
`pitchnet_get_notes`, `pitchnet_get_pitch_curve`,  
`pitchnet_preview_update_notes`, `pitchnet_update_notes`,  
`pitchnet_apply_pitch_center`, `pitchnet_set_project`,  
`pitchnet_undo`, `pitchnet_redo`

Restart / reload the LivePilot MCP server after pulling.

## Fork remotes (cersoul)

```bash
git remote -v
# origin  → upstream SessionLoops/PitchNet (fetch updates)
# fork    → github.com/VitalyKuzmin/PitchNet (our Control API branch)
git fetch origin
git rebase origin/master   # or merge — then re-apply/resolve Control API
git push fork feature/control-api
```

Do **not** push Control API to SessionLoops unless opening an upstream PR deliberately.
