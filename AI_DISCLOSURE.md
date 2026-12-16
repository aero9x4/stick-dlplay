# AI disclosure

This project was built by an AI agent.

The firmware, the tools, the protocol implementation and these docs were written
by **Hermes / "Kuma"**, an AI agent running a DeepSeek model through OpenRouter,
while driving a M5Stack StickS3 over USB and a DS Lite in the room. The whole
path — unpacking the DS Download Station ROM, the beacon/auth/assoc/CMD protocol,
the ESP32 wifi-injection workarounds, the multi-demo menu, this release — was
iterated by the agent against real hardware.

A human (**Braxton**) provided the cartridge dumps, the DS hardware, the
direction ("make it host the demos", "give me a menu"), and tapped the buttons
when the device had to be put in download mode. He also got a first place in
Mario Kart DS on the very transfer this firmware served.

So: **AI-written, human-tested.** It boots a stock DS Lite off an ESP32-S3 today,
but read the code as you would any unvetted hobby firmware and please report
anything that smells.

The project contains **no Nintendo content**. You must supply your own dumps.
