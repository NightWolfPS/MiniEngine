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
