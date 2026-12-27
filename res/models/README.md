# Offline phrase analysis

The timeline editor reads audio locally. Its suggestions stay in the draft
until the DJ accepts and saves changes. Section changes can be detected
without a grid. Estimating the meter requires a beat grid.

## Bundled model

The default resource is Kybernetria's experimental [phrase-v1.bin](phrase-v1.bin)
from [4bb3575b9b](https://github.com/Kybernetria/mixxx/commit/4bb3575b9ba6b7c3aff08c936e8abce6f768add2).
It is an 85,492-byte MXPHR001 model. Its SHA-256 is
`74ca6eed864cc5edf7eedaa313f35ffa4a3199aa79005bb0babd332b70b8db9c`.

Kybernetria credits section layouts from [Raveform by Taejun Kim and
collaborators](https://huggingface.co/datasets/taejunkim/raveform) and drum
performances from the [Groove MIDI Dataset v1.0.0 by Google LLC](https://magenta.withgoogle.com/datasets/groove).
Both sources use [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).
The training arrangements used rounded section lengths, grouped role labels,
tempo-adjusted drums and synthetic accompaniment. The original commit reports
better detection on rendered examples than on live recordings.

Configure with `-DEMBED_PHRASE_MODEL=OFF` to omit the model. The timeline
editor still supports manual editing.
