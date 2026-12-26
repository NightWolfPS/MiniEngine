# Audio assets

Place game audio assets in this directory. The runtime audio pipeline currently accepts OGG Vorbis files.

Suggested organization:

- `audio/music/` — background music tracks
- `audio/ambience/` — scene ambience loops
- `audio/effects/` — gameplay sound effects
- `audio/player/` — player movement and action sounds

Use project-relative paths when referring to assets, for example:
`audio/effects/door_open.ogg`.

Audio files in this directory are copied beside the development executable and included in standalone game packages.

## Lua playback

Non-positional playback (music, UI sounds):

```lua
local music_id = audio.play("audio/music/theme.ogg", "music", 0.8, true)
```

Spatial playback uses world coordinates. The active camera automatically controls
the audio listener position and orientation:

```lua
local source_id = audio.play_3d(
    "audio/effects/machine.ogg",
    "environment",
    4, 1, -6, -- source position (x, y, z)
    1.0,      -- volume
    true,     -- looping
    1.0,      -- full-volume distance
    25.0,     -- maximum distance
    1.0       -- attenuation rolloff
)
```

For a moving source, update its world position while it is playing:

```lua
audio.set_position(source_id, x, y, z)
```

`audio.play()` remains non-spatial. Use `audio.play_3d()` for sounds that should
be positioned in the world. The `min_distance`, `max_distance`, and `rolloff`
arguments are measured in scene world units.
