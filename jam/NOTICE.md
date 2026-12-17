# Wormhole Jam

Copyright (C) 2026 Piotr Lenarcik

The code in this folder is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by the
Free Software Foundation, version 3 (`LICENSE.md` beside this file).

It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU Affero General Public License for more details.

Wormhole Jam is built with:

- `../common/`, under the MIT licence (`../common/LICENSE`);
- JUCE 9, under its AGPLv3 option;
- AOO and Opus, fetched by `../CMakeLists.txt` at pinned tags, each under its
  own licence. AOO's is not yet confirmed (its licence file BSD, its site
  GPLv2+); both fit AGPLv3;
- for the standalone's ASIO devices, the ASIO SDK headers JUCE carries
  (`juce_audio_devices/native/asio`), (c) Steinberg Media Technologies GmbH,
  under the GPLv3, which fits AGPLv3. ASIO is a trademark of Steinberg.
