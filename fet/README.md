# Kolektyw FET

Kompresor/limiter FET w stylu klasycznego 1176 (VST3, macOS arm64). Osobny projekt w tym repo; build: `.github/workflows/build-fet.yml` → gałąź `builds-fet`.

- Input (−20…+40 dB) wbija sygnał w stały próg, Output wyrównuje poziom.
- Attack 1–7 (800 µs → 20 µs), Release 1–7 (1,1 s → 50 ms), 7 = najszybciej jak w oryginale; powrót zależny od programu.
- Ratio 4 / 8 / 12 / 20 / ALL („wszystkie przyciski”: ostrzej, krzywa przegina się przy bardzo głośnym sygnale, więcej zniekształceń).
- Charakter FET (2. harmoniczna rośnie z GR) + miękkie nasycenie stopnia wyjściowego, 2x oversampling.
- Mix (równoległa kompresja), SC HPF 100 Hz, Stereo Link, wskaźnik VU (GR / OUT).

Testy offline: `cmake -S fet -B build -DFET_BUILD_TESTS=ON && cmake --build build --target FetTests`.
