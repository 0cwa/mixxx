# Offline phrase analysis

The timeline editor reads audio locally. Its suggestions stay in the draft
until the DJ accepts and saves changes. A reviewed meter takes precedence over
the estimator. When there is no reliable beat grid the detector can still
suggest structural cuts, but cannot snap to bars or subdivide long phrases.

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

## Trying a local context model

To replace the embedded resource for a development build, configure with
`-DEMBED_PHRASE_MODEL=ON -DPHRASE_MODEL_FILE=/absolute/path/phrase-v2.bin`.
Clear the cache entry with `-DPHRASE_MODEL_FILE=` to return to the default.
The path is a build input. Mixxx has no runtime dependency on Python, a
network service or the original file. CMake checks the format tag and byte
count and records the resource digest. The loader also validates the digest,
threshold, normalization and weights before using the model.

The [training and export code](https://github.com/0cwa/phrase-detection/tree/phrase/training-inputs/training)
documents the exact MXPHR002 layout. No v2 checkpoint is included here.
Evaluate the particular checkpoint and check its provenance before distributing
a build. In particular, sparse or approximate training labels do not establish
reliable role recognition or downbeat accuracy.

### Feature and inference contract

Both formats process ten frames per second. The context extractor sums
channel powers before taking logarithms. The first 32 inputs are log amplitudes
in quarter-octave bands starting at 35 Hz, with outlying bins folded into the
outer bands. The last two inputs are full-band and sub-bass log amplitude.
These 34 values share a track reference, the 90th percentile full-band level.

Between them are two sets of spectral distances. Use the fourth root of band
power, normalize the spectrum to unit length above the noise floor and take
one minus the dot product against past frames. The first 32 distances average
over 0.5 seconds at lags of 0.5 through 16 seconds. The next 30 average over
2 seconds at lags of 2 through 60 seconds. Incomplete history has distance one.

MXPHR002 is 1,230,008 bytes. Eleven dilated convolutional layers feed a linear
readout of the current hidden frame and the unpadded track mean. The outputs
are soft and hard boundary scores, beat, downbeat, six roles and vocal activity.
The calibrated soft score proposes cuts. The hard score helps preserve distinct
sections with the same role. The classic detector retains its two-score peak
rule and supplies no vocal contrast.
