# Minimum phone requirements

For the emulator described in `PLAN.md`. Written 2026-12-30.

**These are mostly estimates.** Only the test phone has been measured (last in M13, 2027-01-02), all others are compared with it by their benchmark scores.
On the test phone Windows 98 runs well: its desktop is there after 7 to 8 seconds. Windows 2000 needs 21 to 23 seconds, Windows XP 30 to 36 (M13). All times are in [docs/TIMES.md](docs/TIMES.md).

## 1. Required for everything

| Item | Requirement |
|---|---|
| Processor | 64-bit ARM (ARMv8) |
| Android | **64-bit Android**, version 10 or newer |
| Graphics | OpenGL ES 3.0 (3.2 for 3D acceleration) |
| JIT | The phone must allow apps to generate code. Tested per phone by the M0 test app |

**Check for 64-bit Android before buying a very cheap phone.** Some have a 64-bit chip but run 32-bit Android, and the emulator will not install there. A device-info app must show `arm64-v8a`, or run:
```
adb shell getprop ro.product.cpu.abilist
```

## 2. Requirements by goal

One fast core does nearly all the work, so the **single-core** score decides. Number of cores and "GHz" on the box say little.

| Goal | Fast core at least | Geekbench 6 single-core: minimum | Comfortable | RAM: minimum | Comfortable | Free storage |
|---|---|---|---|---|---|---|
| Windows 98 | Cortex-A75 | **400** | 700+ | 4 GB | 4 GB | 8 GB |
| Windows 2000 | Cortex-A76 | **700** | 800+ | 4 GB | 6 GB | 16 GB |
| Windows XP | Cortex-A76, 2.4 GHz | **790** | 1000+ | 6 GB | 8 GB | 16 GB |
| 3D games from about 1998 (Voodoo 2) | Cortex-A76, 2.4 GHz | **790** | 1000+ | 4 GB | 6 GB | 16 GB |
| Direct3D 9 / OpenGL (SVGA 3D) | Cortex-A78 | **1000** | 1700+ | 8 GB | 8 GB | 20 GB |

- **USB:** the virtual tablet, keyboard and stick need nothing extra. Real USB devices need a phone with USB host (OTG) support.
- **Virtual RAM does not count.** "4 GB + 4 GB" on the box is a 4 GB phone.
- **3 GB phones** may run Windows 98, but Android will close the app more often.

The 790 limit is the level of your test phone, because the plan's speed targets are set for it.

**Your moto g power 2026** (score 793, 8 GB) just meets the minimum for everything up to XP and Voodoo 2, with nothing to spare. It is below the minimum for Direct3D 9.

## 3. Too weak

Phones with **only Cortex-A53 or A55 cores** are not supported. Example: Unisoc SC9863A, score about 196, a quarter of your test phone. Windows 98 might start but would be unpleasantly slow.

## 4. Example phones: lowest suitable model per maker

The number is the Geekbench 6 single-core score. Always pick a version with enough RAM for the goal (table above).

| Maker | Windows 98 | Windows 2000 | Windows XP and 3D, comfortable |
|---|---|---|---|
| **Samsung** | Galaxy A06 - Helio G85, 410 | Galaxy A07 4G - Helio G99, 732 | Galaxy A26 - Exynos 1380, 1010 |
| **Motorola** | moto g06 - Helio G81, ~400 | moto g (2026) - Dimensity 6300, 799 | moto g stylus (2025) - 1018 |
| **Xiaomi** | Redmi A5 - Unisoc T7250, ~430 * | Redmi 15C 5G - Dimensity 6300, ~790 * | POCO X7 - Dimensity 7300, 1024 |
| **Honor** | X5c - Helio G81, ~400 * | not checked | Magic8 Lite - Snapdragon 6 Gen 4, 1092 |
| **Tecno** | Spark Go 3 - Unisoc T7250, ~430 * | Spark 40 Pro+ - 731 | not checked |
| **Infinix** | Smart 10 (4 GB version) - Unisoc T7250, ~430 * | Hot 60 Pro+ - 727 | not checked |
| **realme** | C71 - Unisoc T7250, ~430 * | not checked | not checked |
| **vivo** | Y05 - Unisoc T7225, no score found, same core type as above | not checked | not checked |
| **OPPO** | - | A6x **5G** - Dimensity 6300, ~790 * | not checked |
| **Nothing** | - | - | CMF Phone 1 - Dimensity 7300, 1028 |
| **Sony** | - | - | Xperia 10 VII - 1024 |
| **OnePlus** | - | - | Nord CE5 - Dimensity 8350, 1310 |
| **Google** | - | - | Pixel 9a / 10a - Tensor G4, ~1750 |

\* Score of the chip, not of this exact phone.
"-" means I found no cheaper suitable model from that maker, so take the one to the right.

**Notes**
- **Best value for a cheap start:** Galaxy A07 4G. It was listed from about $131 against $125 for the A06, and is almost twice as fast.
- **Lowest for Direct3D 9 in comfort:** Pixel 9a / 10a (8 GB).
- **The same name can hide different chips.** The Galaxy A07 and OPPO A6x are each sold in 4G and 5G versions with different processors. Check the chip, not only the name.
- **RAM confirmed in specifications:** Galaxy A06 4 GB, Galaxy A07 4G 4-8 GB, moto g06 4/8 GB, Redmi A5 4 GB, Honor X5c 4 GB, Spark Go 3 4 GB, Smart 10 3/4 GB, realme C71 4-8 GB, vivo Y05 4 GB, CMF Phone 1 6/8 GB, Magic8 Lite 8 GB, Pixel 9a/10a 8 GB. Check it yourself for the others.

## 5. Not confirmed

- **None of these phones has been tested**, only compared by specifications and benchmark scores.
- **USB OTG** could not be confirmed for any example. Plug in a USB mouse with an adapter to check.
- **64-bit Android** could not be confirmed for each example either. Use the check in section 1.
- Models and prices differ by country and change quickly.

## Sources

- Scores by phone: https://www.techrankup.com/en/smartphones-performance-ranking/geekbench-6/
- Unisoc T7250: https://www.notebookcheck.net/Unisoc-T7250-T615-Processor-Benchmarks-and-Specs.929759.0.html
- Unisoc SC9863A: https://www.notebookcheck.net/UNISOC-SC9863A-SoC-Benchmarks-and-Specs.426937.0.html
- Helio G81: https://www.notebookcheck.net/Mediatek-Helio-G81-Processor-Benchmarks-and-Specs.976930.0.html
- Galaxy A07 prices: https://www.kimovil.com/en/where-to-buy-samsung-galaxy-a07
- Galaxy A06 and A07: https://nanoreview.net/en/phone-compare/samsung-galaxy-a07-4g-vs-samsung-galaxy-a06
- moto g06: https://benchmarks.ul.com/hardware/phone/Motorola+Moto+G06+review
- Redmi A5: https://benchmarks.ul.com/hardware/phone/Xiaomi+Redmi+A5+review
- Redmi 15 series: https://www.notebookcheck.net/Xiaomi-Redmi-15-Series.1139111.0.html
- Infinix Smart 10: https://benchmarks.ul.com/hardware/phone/Infinix+Smart+10+review
- Tecno models: https://www.gsmarena.com/tecno-phones-120.php
- realme C71: https://www.gsmarena.com/realme_c71-13931.php
- vivo Y05: https://www.vivo.com/sg/products/param/y05
- OPPO A6x 5G: https://www.gsmarena.com/oppo_a6x_5g_(global)-14414.php
- Honor X5c: https://m.gsmarena.com/honor_x5c-14251.php and Magic8 Lite: https://m.gsmarena.com/honor_magic8_lite-review-2908.php
- CMF Phone 1: https://benchmarks.ul.com/hardware/phone/Nothing+CMF+Phone+1+review
- Pixel 9a and 10a: https://www.tomsguide.com/phones/google-pixel-phones/pixel-10a-vs-pixel-9a
- 64-bit Android and `arm64-v8a`: https://developer.android.com/ndk/guides/abis
- From general knowledge, not looked up: that some cheap phones run 32-bit Android on a 64-bit chip.
