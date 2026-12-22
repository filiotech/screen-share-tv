# Screen Share TV

Mirror your iPhone, iPad or Mac screen on your Amazon Fire TV over your home network.

Share photos and videos, give a presentation, follow indoor training apps on a bigger screen, or use your TV as a second display for your Mac. It works with the Screen Mirroring button already on your Apple device, so there is nothing else to install on it.

**Completely free. No adverts. No subscriptions. No time limits.**

![Screen Share TV start screen with three steps for connecting an iPhone or iPad](docs/images/start-screen.png)

## Why I built this

I'm a keen cyclist and the founder of [Surrey Cycling Club](https://surreycyclingclub.co.uk/), and I train indoors through the winter. I wanted to see my rides on the TV instead of a small phone or iPad screen, and sometimes to use the TV as a second display for my iMac.

I tried several apps, but wanted something simpler: no adverts, no subscription and nothing cutting out halfway through a workout. So I built my own, on top of the excellent work of the UxPlay and RPiPlay developers.

I made it for myself first. Now it's free for everyone, and the code is open for anyone to use or improve.

**Rafal Kukla**

## Features

- Screen mirroring with sound from iPhone, iPad and Mac
- Extended display for Mac
- Hardware video decoding, with sound kept in step with the picture
- Your own name for each TV
- Simple screens made for the Fire TV remote
- Private by design: see [Privacy](#privacy)

## Good for

- Photos and videos
- Presentations and documents
- Indoor training apps
- Background scenes, such as a Christmas video or a slideshow used as a screen saver
- A second display for your Mac

It is not a good choice for fast games. See [Known limits](#known-limits).

## Getting started

1. Open Screen Share TV on your Fire TV.
2. Connect your iPhone, iPad or Mac to the same network as your Fire TV.
3. Open Control Centre. On a Mac, it is in the menu bar.
4. Select **Screen Mirroring**.
5. Choose your TV from the list.

**To stop,** press **Back** on the Fire TV remote, or stop mirroring in Control Centre.

**To rename your TV,** select **Name this TV** in the app. This helps if you have more than one Fire TV.

**To use your TV as a second display,** connect your Mac, then choose the extended display option in its display settings.

## Compatibility

Screen Share TV is built for Fire TV devices with Fire OS 6 or later. It should work with any iPhone, iPad or Mac that supports AirPlay screen mirroring.

| Tested with | What was tested |
|---|---|
| Fire TV Stick 4K Max (2021), Fire OS 7 | Running the app |
| iPhone and iPad | Screen mirroring |
| Mac | Screen mirroring and extended display |

This version is for Fire OS. A version for Fire TV devices with Vega OS is in development.

### Known limits

- Some streaming services block mirroring of protected films and programmes, so you may see a black screen. Screen Share TV does not bypass this. Use the service's own Fire TV app instead.
- Audio-only AirPlay is not supported.
- There is always a small delay between your device and the TV. I don't recommend it for gaming that needs very low latency and a high refresh rate.

## Troubleshooting

**My TV is not in the list**

Check that Screen Share TV is open and that both devices are on the same network. Guest networks and some router settings stop devices from finding each other.

**The picture is delayed or stutters**

Use 5 GHz Wi-Fi if you can, move the devices closer to the router, and pause large downloads.

**One video is black, but everything else works**

The app or service is probably blocking mirroring for that video. See [Known limits](#known-limits).

## Privacy

We collect no personal data. Your screen goes to your TV over your home network and is never recorded by the app.

We have added no:

- analytics
- cookies
- trackers
- adverts
- accounts

It is totally free, with no time limits. It is also transparent: all the code is here, so anyone can check what the app does.

If you install it from the Amazon Appstore, Amazon may collect its own information about apps. The [privacy policy](PRIVACY.md) explains the difference.

## How it works

The protocol library of [UxPlay](https://github.com/FDH2/UxPlay), used unchanged, handles the AirPlay session. Screen Share TV adds what a Fire TV needs: discovery on the home network, hardware video decoding, sound and picture timing, and screens for a TV remote.

## Building from source

See [BUILD.md](BUILD.md).

| Folder | Contents |
|---|---|
| `fireos/` | The Fire OS app |
| `shared/` | Receiver code and artwork |
| `scripts/` | Tools for fetching the third party source and checking discovery |

## Reporting problems and contributing

Please use [GitHub Issues](https://github.com/filiotech/screen-share-tv/issues). It helps to include:

- your Fire TV model and Fire OS version
- your Apple device and its software version
- what happened, and how to make it happen again

Remove personal details before you post. Fixes and test results from other Fire TV models are very welcome. For a larger change, please open an issue first.

## Acknowledgements

Screen Share TV would not exist without the people who built open source AirPlay receivers before it:

- [UxPlay](https://github.com/FDH2/UxPlay), started by antimof and now developed by F. Duncanh and contributors
- [RPiPlay](https://github.com/FD-/RPiPlay), by Florian Draschbacher and contributors
- AirplayServer, by dsafa22
- [ShairPlay](https://github.com/juhovh/shairplay), by Juho Vähä-Herttua and contributors
- [playfair](https://github.com/EstebanKubata/playfair), by EstebanKubata

Thank you all. These developers are independent of Screen Share TV and do not endorse it, so please report problems with this app here.

## Encryption

Screen Share TV uses OpenSSL and the `playfair` library included in UxPlay to connect to your device and decrypt the stream it sends. It uses encryption for nothing else. Rules on encryption software differ between countries, so check yours before you use or share it.

## Licence

Copyright © 2026 FilioTech Limited

Screen Share TV is licensed under the GNU General Public License, version 3. FilioTech Limited’s own code may also be used under any later version of that licence. You may use, study, change and share it under those terms. It comes without any warranty. See [LICENSE](LICENSE).

Details of the other open source software in the app are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## About

Developed by [Rafal Kukla](https://github.com/rafalkukla) and published by [FilioTech Limited](https://www.filiotech.com/), an independent technology company in Surrey, United Kingdom.

This is an independent project. It is not affiliated with or endorsed by Apple or Amazon. AirPlay, FairPlay, iPhone, iPad and Mac are trademarks of Apple Inc. Amazon and Fire TV are trademarks of Amazon.com, Inc. or its affiliates.
