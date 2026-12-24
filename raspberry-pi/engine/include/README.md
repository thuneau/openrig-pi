Left almost empty on purpose. The firmware includes `../deps/tone3000-embedded/...`, which its own
build script puts next to `fw`. With `-I raspberry-pi/engine/include` the compiler finds
`raspberry-pi/engine/deps` for the same path.
