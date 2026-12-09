# Kolektyw Clean

Odszumiacz na live: **zero latencji**, jedna gałka (Clean Amount), ochrona transjentów.

## Jak działa
- Tor audio: kaskada 22 filtrów SVF (low shelf, 20 dzwonów, high shelf). Bez FFT i bez look-ahead w torze, więc latencja wynosi 0 próbek.
- Tor boczny: suma mono → 48 kHz → RNNoise (Xiph, BSD-3, ~88 tys. parametrów) co 10 ms → 22 zyski pasm → mapowanie metodą najmniejszych kwadratów (z 2 iteracjami korekty) na zyski filtrów → rampa 2 ms.
- Ochrona transjentów: szybki detektor obwiedni otwiera filtry w tej samej próbce, w której rośnie sygnał, i trzyma je 15 ms, aż sieć „zobaczy” zdarzenie.
- Clean Amount 0 % = bit-exact przejście. Bypass hosta płynnie zjeżdża redukcją do 0 dB.

## Licencje
- RNNoise: BSD-3-Clause, © Xiph.Org Foundation / Jean-Marc Valin (`third_party/rnnoise/COPYING`). Dodana funkcja `rnnoise_compute_gains`.
- JUCE 8 (licencja JUCE / AGPL dla użytku niekomercyjnego).

## Build
```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKC_BUILD_TESTS=ON
cmake --build build
./build/EngineTests out
```
