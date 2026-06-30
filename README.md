[README.en.md](https://github.com/user-attachments/files/29144228/README.en.md)
# 98-style Boot Sound for ESP32 Series with MAX98357A

This project simply reproduces the boot sound of a retro Japanese PC using an ESP32 and a MAX98357A.

- Please connect a speaker rated at approximately 8 ohms and 2 watts.
- The sound plays automatically on boot.
- That's it.
- If you attach a tactile switch, the sound plays every time you press it.
- Doing it too many times tends to wear off the nostalgic charm ("huh, was it like this...?"), so the trick is not to overdo it.

## Pin Assignment

### MAX98357A

| Pin   | ESP32         |
| ----- | ------------- |
| BCLK  | GPIO1         |
| LRC   | GPIO2         |
| DIN   | GPIO3         |
| SD    | -1 (not connected) |
| GND   | GND           |
| VCC   | 5V            |

### Tactile Switch

| Pin 1 | Pin 2 |
| ----- | ----- |
| GPIO9 | GND   |
