# Third party notices

Screen Share TV is Copyright (C) 2026 FilioTech Limited and is licensed under GPL-3.0-or-later. It is combined with the components below, and the combined app is distributed under GPL-3.0.

The `third-party-source` archive on each release contains the exact source of UxPlay, libplist and OpenSSL used for it. `scripts/fetch-deps.sh` also fetches the source of UxPlay, libplist and OpenSSL at the pinned versions. All three are compiled without changes. The full licence texts are in `fireos/app/src/main/assets/licences`, and the app shows them under **About**.

| Component | Version | Licence | Used for |
|---|---|---|---|
| [UxPlay](https://github.com/FDH2/UxPlay) `lib/` | commit `05b0275` | GPL-3.0. Some files are LGPL-2.1-or-later | AirPlay session, pairing, audio and video streams |
| [playfair](https://github.com/EstebanKubata/playfair), within UxPlay | as above | GPL-3.0 | FairPlay handshake |
| [csrp](https://github.com/cocagne/csrp), within UxPlay | as above | MIT | PIN pairing, not used by this app |
| [llhttp](https://github.com/nodejs/llhttp), within UxPlay | as above | MIT | Reading requests from the phone |
| [libplist](https://github.com/libimobiledevice/libplist) | 2.8.1 | LGPL-2.1-or-later | Property lists |
| [OpenSSL](https://github.com/openssl/openssl) `libcrypto` | 3.5.9 | Apache-2.0 | Ed25519, X25519, AES, SHA-512 |
| [Kotlin standard library](https://github.com/JetBrains/kotlin) | set by the Android Gradle plugin | Apache-2.0 | App code |
| [DM Sans](https://github.com/googlefonts/dm-fonts) | as supplied | SIL OFL 1.1 (`shared/artwork/fonts/OFL.txt`) | Text on the app screens |
| [Gradle wrapper](https://github.com/gradle/gradle) | 9.6.0 | Apache-2.0 | Building only, not in the app |

`fireos/app/src/main/cpp/dnssd_android.c` follows the TXT record layout of UxPlay's `lib/mdnsd/dnssd_mdnsd.c` (LGPL-2.1-or-later, Juho Vähä-Herttua, fduncanh and kgbook).

## Copyright

- **UxPlay:** Copyright (c) 2011-2012, 2018 Juho Vähä-Herttua, 2014 Joakim Plate, 2019 dsafa22, 2021-2024 F. Duncanh. With changes by Florian Draschbacher and the UxPlay contributors.
- **playfair:** by EstebanKubata.
- **csrp:** Copyright (c) 2010, 2013 Tom Cocagne.
- **llhttp:** Copyright Fedor Indutny, 2018.
- **libplist:** Copyright (c) Nikias Bassen and contributors.
- **OpenSSL:** Copyright (c) The OpenSSL Project Authors.
- **Kotlin:** Copyright (c) JetBrains s.r.o. and Kotlin contributors.

The MIT licence text for csrp and llhttp is in `fireos/app/src/main/assets/licences/components.txt`.

## Trademarks

AirPlay, FairPlay, iPhone, iPad, Mac and iOS are trademarks of Apple Inc. Fire TV and Fire OS are trademarks of Amazon.com, Inc. or its affiliates. This project is not affiliated with, endorsed by or sponsored by either company. These names are used only to describe compatibility.
