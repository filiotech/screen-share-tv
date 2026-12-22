# Screen Share TV

Show your iPhone, iPad or Mac screen on your Fire TV over Wi-Fi, using the Screen Mirroring button in Control Centre. Photos, videos and apps all work the same way.

Free. No ads. No time limits.

![The start screen, with three steps for connecting an iPhone or iPad](docs/images/start-screen.png)

## Using it

1. Open Screen Share TV on your Fire TV.
2. Connect your iPhone, iPad or Mac to the same network.
3. Open Control Centre and tap **Screen Mirroring**.
4. Choose your TV from the list.

Press **Back** on the TV remote to stop. **Name this TV** changes the name your device shows.

## Devices

The app is built for Fire OS 6 and later. It has been tested on a Fire TV Stick 4K Max (2021, Fire OS 7) with an iPhone, an iPad and an iMac, including the iMac's extended display. Fire TV devices that run Vega OS cannot use this version.

Some video services do not allow their films and programmes to be mirrored. Audio-only AirPlay is not supported.

## Building

See [BUILD.md](BUILD.md). The app code is in `fireos/`, and the receiver code and artwork are in `shared/`.

## How it works

The protocol library of [UxPlay](https://github.com/FDH2/UxPlay), compiled unchanged, handles the AirPlay session. This project adds discovery on the home network, hardware video decoding, sound kept in step with the picture, and screens made for a TV remote.

## Credits

This app exists because of the people who worked on open source AirPlay receivers before it:

- [UxPlay](https://github.com/FDH2/UxPlay), started by antimof and now developed by F. Duncanh and contributors
- [RPiPlay](https://github.com/FD-/RPiPlay) by Florian Draschbacher and contributors
- AirplayServer by dsafa22
- [ShairPlay](https://github.com/juhovh/shairplay) by Juho Vähä-Herttua and contributors
- [playfair](https://github.com/EstebanKubata/playfair) by EstebanKubata

They are not involved in this app and do not endorse it. Please report problems with it here, not to them.

## Encryption

The app decrypts the mirroring stream it receives and uses encryption for nothing else. It uses OpenSSL and the `playfair` library included in UxPlay. Rules on encryption software differ between countries, so check yours before you use or share it.

## Privacy

The app collects no data and has no accounts, analytics or tracking. See the [privacy policy](PRIVACY.md).

## Licence

Copyright (C) 2026 FilioTech Limited

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. It comes without any warranty. See [LICENSE](LICENSE).

The app includes other open source software. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## About

Published by [FilioTech](https://www.filiotech.com). Developed by Rafal Kukla.

This is an independent project. It was not created or endorsed by Apple or Amazon. AirPlay, FairPlay, iPhone, iPad and Mac are trademarks of Apple Inc. Fire TV is a trademark of Amazon.com, Inc. or its affiliates.
