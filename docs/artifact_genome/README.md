# HEM Artifact Genome

A catalogue of defects found in real AI-generated music, each with a measured fingerprint,
the evidence behind it, and the detector that implements it. An entry is only added when a
human has confirmed by ear that the audio is damaged, and the fingerprint has been checked
against clean music from the same song.

| ID | Name | Status | Detector | Evidence |
|---|---|---|---|---|
| [HEM-AG-0001](HEM-AG-0001.md) | Zero-crossing tick buzz on sustained sub bass | Detected + repaired | `engines/declick/ZeroCrossTicks.*` | 1 song, 1 burst (both channels), labelled by ear |

Machine-readable copy: [genome.json](genome.json).
