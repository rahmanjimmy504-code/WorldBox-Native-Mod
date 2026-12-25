# input/

Alternative to the `apks_url` workflow input: commit the WorldBox
0.51.4 (725) APKM here as `WorldBox_0.51.4-725.apkm`
(190,320,343 bytes, SHA-256
`62db0491bcdac06e52af9be60aab848178f13a9d6059e8878b72e78b1bec2373`).
The workflows verify the hash before extracting anything, so a wrong
file fails loudly. Prefer the URL input — GitHub repos shouldn't carry
a 190 MB binary.
