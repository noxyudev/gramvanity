> Language: **English** | [Русский](README.ru.md)

<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/brand/svg/lockup-transparent-on-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/brand/svg/lockup-transparent-on-light.svg">
  <img alt="gramvanity" src="docs/assets/brand/svg/lockup-transparent-on-light.svg" width="320">
</picture>

<p><strong>A custom TON wallet address ending with your word, handle, or lucky numbers.</strong></p>

<p>
  <a href="https://github.com/noxyudev/gramvanity/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/noxyudev/gramvanity/actions/workflows/ci.yml/badge.svg"></a>
  <a href="https://github.com/noxyudev/gramvanity/releases/latest"><img alt="Release" src="https://img.shields.io/github/v/release/noxyudev/gramvanity"></a>
  <a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/license-PolyForm%20Noncommercial%201.0.0-blue"></a>
  <a href="https://t.me/gramvanity"><img alt="Telegram" src="https://img.shields.io/badge/Telegram-t.me%2Fgramvanity-26A5E4?logo=telegram&logoColor=white"></a>
</p>

</div>

---

Normally, a crypto wallet address looks like a random string such as `UQAbC…7xQ2`.
**gramvanity** finds a real wallet whose address ends with whatever you choose — for example `gram`, `Money`, `VANITY`, or `Mikhail`.

It runs **100% locally** on your computer's graphics card (or CPU) with a clean graphical interface and **requires no programming knowledge**.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/ui-search.png">
    <source media="(prefers-color-scheme: light)" srcset="docs/assets/ui-search-light.png">
    <img alt="gramvanity — Search screen" src="docs/assets/ui-search.png" width="100%">
  </picture>
</p>

---

## Highlights

- **Real, genuine wallets.** Get a standard secret phrase (12 or 24 words) that opens directly in **Telegram Wallet**, **Keeper**, or **My Wallet**.
- **100% offline & private.** No internet connection, account, or sign-up needed to search. Your secret words never leave your computer.
- **Double local verification.** Every hit is independently re-checked before it is shown to you.
- **Live control while searching.** Adjust GPU power, OS process priority, and add, edit, or mute targets on the fly without restarting the GPU.
- **Flexible patterns & estimates.** Combine prefixes and suffixes (`AND / OR`), ignore letter case, mute individual variants, and see calibrated time estimates for your exact hardware.
- **NVIDIA, AMD, Intel & CPU.** Works on CUDA, OpenCL, or CPU (including multi-device setups), with resumable checkpoints so you can pause and continue anytime from **History**.

---

## Demo

<p align="center">
  <img src="docs/assets/brand/motion/promo.gif" alt="gramvanity demo" width="100%">
</p>

---

## What You Need

- A **Windows** or **Linux** computer.
- An **NVIDIA**, **AMD**, or **Intel** graphics card (or just a CPU for shorter endings).
- Nothing else to install or configure.

---

## Installation (1 Step)

### Windows
1. Press the **Win** key, type **PowerShell**, and open it.
2. Paste the command below and press **Enter**:

```powershell
& ([scriptblock]::Create((irm https://raw.githubusercontent.com/noxyudev/gramvanity/main/tools/install-user.ps1).TrimStart([char]0xFEFF)))
```

The installer asks which folder to use, downloads the release, verifies file integrity, and creates a **gramvanity** shortcut in the **Start Menu**. No administrator rights required.

### Linux
Open a terminal and run:

```sh
curl -fsSL https://raw.githubusercontent.com/noxyudev/gramvanity/main/tools/install-user.sh | sh
```

A **gramvanity** launcher is added to your application menu.

### Manual Install (No Commands)
Download the archive for your OS from **[Releases](https://github.com/noxyudev/gramvanity/releases)**, extract it anywhere, and launch `ui/gramvanity-ui.exe` (on Linux: `ui/gramvanity-ui`).

---

## How to Use

1. **Open the app.** Launch **gramvanity** from the Start Menu (or run `ui/gramvanity-ui.exe` directly on Windows, `ui/gramvanity-ui` on Linux) — the Control Center opens in your browser.
2. **Choose your desired address.**
   - Pick your wallet type: **Telegram Wallet** (selected by default) or **Keeper / My Wallet** (`bip39-12`).
   - Type the ending you want (for example, `_gram` or `Money`). You can add multiple targets, mute individual variants, or edit targets live while searching.
3. **Click the orb to start.**
   - By default, gramvanity uses 65% GPU power so your PC stays responsive and quiet. You can adjust it anytime.
   - You can minimize or close the browser — the search keeps running in the background and notifies you when a match is found.
   - Stop anytime and resume later from the exact same spot on the **History** tab.
4. **Save your secret phrase.**
   - Once a hit appears, click **Phrase** and write the words down on paper.
   - For **Keeper / My Wallet**, simply import those words in the wallet app (W5 format).
   - For **Telegram Wallet**, there is one extra step — **activating the address** (send `0.05 GRAM` to the new address and click **Activate** right inside the app). Full guide: [docs/tg-wallet.md](docs/tg-wallet.md).

---

## How Long Does It Take?

The longer the ending, the longer the search. Each extra character multiplies the average time by roughly **64×**.

Reference times on a modern gaming GPU (e.g. RTX 4070 Ti at 100% power):

| Ending length | Example | Average time |
|---|---|---|
| **4 characters** | `…gram` | ~25 seconds |
| **5 characters** | `…Money` | ~30 minutes |
| **6 characters** | `…VANITY` | ~1–2 days |
| **7 characters** | `…Mikhail` | ~2–3 months |

> Finding a match is random: it might take 5 minutes or 2 hours. Pausing and resuming tomorrow never loses progress.
>
> **Tip:** 1–2 character endings are very common and barely stand out. For a clean, recognizable address, **5 or more characters** is a good choice.

---

## 4 Security Rules

1. **Keep your secret phrase and job folders private.** Anyone with your words or files from `results/` / `data/jobs/` can access the wallet. Never share them.
2. **Test with a small amount first.** Before moving real funds, import the phrase into your wallet, verify the address character by character, and send a small test transfer.
3. **Write the words on paper and delete the job folder.** After verifying your wallet and backing up the phrase safely, delete the job folder.
4. **Never use addresses marked `UNVERIFIED`.** That flag means the address did not pass independent verification.

---

## Troubleshooting

- **GPU not detected.** Update your graphics driver from the official NVIDIA / AMD / Intel website (on Linux, make sure the OpenCL package for your GPU is installed).
- **Want to check your setup?** Open the **Devices** tab in the UI and run **System Check** — it verifies your environment and measures your exact GPU speed.
- **PC goes to sleep during long runs.** Temporarily disable sleep mode in your Windows power settings.

---

## Uninstalling

Run the uninstaller from your installation folder:

```powershell
# Windows
powershell -ExecutionPolicy Bypass -File tools\uninstall.ps1
```

```sh
# Linux
sh tools/uninstall.sh
```

By default, only program files and the shortcut are removed — **your found addresses in `results/` and `data/jobs/` are kept**. To remove everything including user data, pass `-Full` (Windows) or `--full` (Linux).

---

## For Advanced Users & Developers

If you want to run searches from the command line, write advanced patterns, merge checkpoints, or build from source:

- **Control Center (UI) contract & internals:** [docs/ui.md](docs/ui.md)
- **Telegram Wallet & activation deep dive:** [docs/tg-wallet.md](docs/tg-wallet.md)
- **CLI usage, pattern syntax, checkpoints & building from source:** [opencl/README.md](opencl/README.md)
- **Architecture & locking:** [docs/architecture.md](docs/architecture.md)
- **Automated dev environment setup:** `tools/setup-dev.ps1` (Windows), `tools/setup-dev-linux.sh` (Linux), and `docker/`

---

## Credits & License

- **Original project:** [necrovolt/seedvanity](https://github.com/necrovolt/seedvanity) ([miutalk](https://t.me/miutalk) & [Vibes 18+](https://t.me/vibes)).
- **This fork:** maintained by **[noxyu](https://t.me/pauper)**.
- **Project channel:** [t.me/gramvanity](https://t.me/gramvanity).

Released under the **PolyForm Noncommercial License 1.0.0** ([LICENSE](LICENSE), [NOTICE](NOTICE)) — free for personal, educational, and non-commercial use; commercial use is not permitted. Provided as-is without warranty; you are responsible for verifying every address before using it.
