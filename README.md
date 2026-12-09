# Kolektyw Clean

Wtyczka VST3 do usuwania tła z wokalu na żywo. **Zero dodatkowej latencji.** Mózg: DeepFilterNet3 (wersja low-latency, zero look-ahead).

- Tor audio: kaskada 32 filtrów SVF (półka niska, 30 dzwonów, półka wysoka) ustawionych na pasma ERB sieci. Brak FFT i look-ahead w torze → 0 próbek latencji, null bit-exact przy Amount 0.
- Tor boczny: suma mono → 48 kHz → DeepFilterNet3-LL co 10 ms (osobny wątek) → 32 maski ERB → re-mix z limitem tłumienia (wokal + lim·reszta, limit 0–40 dB z Amount) → mapowanie najmniejszymi kwadratami (2 iteracje korekty) na zyski filtrów → wygładzanie (otwarcie 2 ms, zamknięcie 25 ms).
- Parametry: Amount (0–100 %, domyślnie 50 %), Bypass. Build sieci (Rust, `third_party/kc_dfn`) tylko w GitHub Actions; lokalnie używany jest stub.
- Ochrona transjentów: szybki detektor obwiedni otwiera filtry w tej samej próbce, w której rośnie sygnał, i trzyma je 15 ms, aż sieć „zobaczy” zdarzenie.
- Clean Amount 0 % = bit-exact przejście. Bypass hosta płynnie zjeżdża redukcją do 0 dB.

## Licencje
- DeepFilterNet (Hendrik Schröter), kod i wagi: MIT OR Apache-2.0 – https://github.com/Rikorose/DeepFilterNet (rev 7b14b89, model DeepFilterNet3_ll).
- JUCE 8 (licencja JUCE / AGPL dla użytku niekomercyjnego).

## Build
```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKC_BUILD_TESTS=ON
cmake --build build
./build/EngineTests out
```
