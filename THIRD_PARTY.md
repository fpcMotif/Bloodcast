# Third-party material

## IconMCP icons

`native/icons.inc` holds icons from [iconmcp.com](https://iconmcp.com). The bolt in the app icon,
`assets/Bloodcast.icon`, and in `native/mac/bloodcast_mac.m` comes from there too. They are used under this
license:

> MIT License
>
> Copyright (c) 2026 UI8
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
> associated documentation files (the "Software"), to deal in the Software without restriction,
> including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense,
> and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so,
> subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all copies or substantial
> portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT
> LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN
> NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
> WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
> SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

## Emoji and symbols

`emoji_data.blood` holds the names, order and search words of emoji and symbols, from Unicode's emoji list,
character data and CLDR annotations, Copyright (c) Unicode, Inc. They are used under
[the Unicode license](licenses/UNICODE-LICENSE.txt). The pictures come from the system's own font.

## Inter

On Linux, Bloodcast comes with the font [Inter](https://rsms.me/inter/), Copyright (c) 2016 The Inter Project
Authors, in `assets/linux/Inter.ttf`, cut down to the letters and weights it draws. It is used under
[the SIL Open Font License](licenses/INTER-LICENSE.txt).

## Blood

Bloodcast is written in [Blood](https://github.com/anomalyco/blood), Copyright (c) 2026 Anomaly, and the
app contains its runtime and interface library. See [its MIT license](licenses/BLOOD-LICENSE.txt), [the
works it builds on](licenses/THIRD-PARTY-NOTICES.md) and [the Unicode license](licenses/UNICODE-LICENSE.txt).

## BloodHeroUI

The empty view and its button are components of [BloodHeroUI](https://github.com/Porabuild/BloodHeroUI) 0.2.0,
Copyright 2026 BloodHeroUI contributors, which the app contains. It is used under
[the Apache License 2.0](licenses/BLOODHEROUI-LICENSE.txt). [Its notices](licenses/BLOODHEROUI-NOTICE.txt) name the
works it builds on, among them HeroUI and the Lucide icons.

## Leech

The glow of the selected row, in `glow.blood`, is modelled on the Metal shaders of
[Leech](https://github.com/cyriltovena/leech), Copyright (c) 2026 Cyril Tovena, and its setup code comes from
there. It is used under [its MIT license](licenses/LEECH-LICENSE.txt).

## Wayland protocols

`native/linux/protocols` holds three protocols of wlroots, which the Linux app is built with. Copyright © 2017 Drew
DeVault, © 2018 Simon Ser and © 2018 Ilia Bozhinov. They are used under this license:

> Permission to use, copy, modify, distribute, and sell this software and its documentation for any purpose is hereby
> granted without fee, provided that the above copyright notice appear in all copies and that both that copyright notice
> and this permission notice appear in supporting documentation, and that the name of the copyright holders not be used in
> advertising or publicity pertaining to distribution of the software without specific, written prior permission. The
> copyright holders make no representations about the suitability of this software for any purpose. It is provided "as is"
> without express or implied warranty.
>
> THE COPYRIGHT HOLDERS DISCLAIM ALL WARRANTIES WITH REGARD TO THIS SOFTWARE, INCLUDING ALL IMPLIED WARRANTIES OF
> MERCHANTABILITY AND FITNESS, IN NO EVENT SHALL THE COPYRIGHT HOLDERS BE LIABLE FOR ANY SPECIAL, INDIRECT OR CONSEQUENTIAL
> DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
> OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
