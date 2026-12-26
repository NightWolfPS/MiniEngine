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

## Entity audio sources

An entity can own a spatial audio source. Configure it once from its entity script,
usually in `on_start(id)`:

```lua
function on_start(id)
    -- Starts a looping 3D source attached to this entity.
    engine.set_audio_source(
        id,
        "audio/ambience/ventilation.ogg",
        "environment",
        0.65, -- volume
        true, -- looping
        1.0,  -- full-volume distance
        18.0, -- maximum distance
        1.0   -- rolloff
    )
end
```

The source follows the entity's world transform (including its parent hierarchy).
Its settings are stored with the scene entity. Supported buses are
`environment`, `effects`, and `music`.

For a one-shot source, pass `false` for looping. It starts automatically once
when the scene runs. It will not restart when it finishes; call
`engine.play_audio_source(id)` to play it again. Use
`engine.stop_audio_source(id)` to stop the attached source. Calling
`engine.set_audio_source(id, "", "environment")` removes its audio asset
configuration.
