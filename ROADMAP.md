# Roadmap

The order below is the order of work. Each stage ends with a test on two computers on two networks, with the plugin loaded in FL Studio.

## 1. Audio while FL Studio is in the background

What the other person sends is heard through the plugin's processing, and what they hear is captured there. Both therefore stop whenever the DAW stops calling the plugin. FL Studio does this when its "Auto close" audio setting is on, because it then releases the audio device as soon as another application is selected or FL Studio is minimized. Its "Smart disable" setting, which switches off inactive plugins, may have a similar effect and needs a test. Turning both off for DAW Share is the remedy that needs no new release, and it goes into the README first.

The requirement is that incoming audio keeps playing whatever FL Studio is doing. When the plugin has not been called for about a quarter of a second, it plays incoming audio through an output device that it opens itself, and it hands playback back when the calls resume. Only one of the two reads the incoming buffer at any time. On Windows this is done only while the DAW is not in front, so that an exclusive driver is free when the DAW takes its device back. Outgoing live audio cannot continue while the DAW produces none, so the window states that the other person is receiving nothing.

## 2. Voice chat beside the mix

Voice has four requirements. It never enters the DAW's buffers, so it cannot appear in a bounce, a take or the live stream. Its one-way delay stays under 150 ms. It does not wait behind file or live audio data. It works while FL Studio is in the background and while the plugin window is closed.

The first two requirements give voice its own path on each computer. The plugin opens the chosen microphone and headphones itself, apart from the DAW's device, and runs them from the processor so that closing the window changes nothing. Speech is sent as mono Opus in its voice mode, in 10 or 20 ms frames at about 32 kbit/s with forward error correction, unordered and without retransmission, and played through a jitter buffer of 40 to 60 ms in place of the half second used for live audio.

The third requirement gives voice a second peer connection. All channels of one libdatachannel connection share a single send queue, and a file transfer is allowed to fill it with 8 MiB, which is more than three seconds of delay on a 20 Mbit/s upload. The two plugins exchange the codes for the second connection over the first, so nothing is typed. The sender also keeps less file data queued while voice is on, because both connections share the same internet link. An older version of the plugin ignores the request, and the window then says that the other person cannot talk.

Talk is a button that stays on until pressed again, since a held key reaches only the focused window. The microphone is closed until then. Headphones are assumed, and echo cancellation is added if use with speakers shows that it is needed.

The stage begins with a small experiment that decides the design: a plugin inside FL Studio opens the microphone and headphones while FL Studio is using its own device. FL Studio on macOS is permitted to use the microphone. On Windows an ASIO driver may hold its interface exclusively, in which case voice needs a different microphone. If the plugin cannot open the devices, voice moves to a small companion program that the plugin starts and talks to on the same computer.

## 3. Friends

People who have connected once ask each other for a session from the start screen, with no account. A Puter username replaces the spoken code for the first session. The code server receives only a token limited to its sign-in page. What remains is a test with a real Puter sign-in and two settings on the code server; the button stays hidden until they are set.

## Later

Resuming a transfer after a dropped connection, and signed installers for Windows and macOS.
