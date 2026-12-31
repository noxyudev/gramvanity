# gramvanity

> Language: **English** | [Русский](README.ru.md)

[![CI](https://github.com/noxyudev/gramvanity/actions/workflows/ci.yml/badge.svg)](https://github.com/noxyudev/gramvanity/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/noxyudev/gramvanity)](https://github.com/noxyudev/gramvanity/releases/latest)
[![License](https://img.shields.io/badge/license-PolyForm%20Noncommercial%201.0.0-blue)](LICENSE)

**A custom TON wallet address ending with your word, handle, or lucky numbers.**

Normally, a wallet address looks like a random string such as `UQAbC…7xQ2`.
**gramvanity** finds a real wallet whose address ends with whatever you choose — for example `HELLO`, `777`, or your nickname.

It runs locally on your computer's graphics card, comes with a clean graphical interface, and **requires no programming knowledge**.

Project channel: **[t.me/gramvanity](https://t.me/gramvanity)**

![gramvanity — New Search](docs/assets/ui-search.png)

---

## Why It Is Safe & Genuine

- **A real wallet.** You get a normal secret phrase (12 or 24 words) that opens directly in **Telegram Wallet**, **Keeper**, or **My Wallet**.
- **100% offline search.** No internet connection, account, or sign-up is needed to search. Your secret words never leave your computer.
- **Double verification.** Every hit is independently re-checked by a separate verifier before it is shown to you.

---

## What You Need

- A **Windows** or **Linux** computer.
- An **NVIDIA**, **AMD**, or **Intel** graphics card.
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

1. **Open the app.** Launch **gramvanity** from the Start Menu — the web interface opens in your browser.
2. **Choose your desired address.**
   - Pick your wallet type: **Telegram Wallet** (selected by default) or **Keeper / My Wallet** (`bip39-12`).
   - Type the ending you want (for example, `777` or `HELLO`). You can add multiple targets at once.
3. **Click Start.**
   - By default, gramvanity uses 65% GPU power so your PC stays responsive and quiet. You can raise it to 100% anytime.
   - You can minimize or close the browser — the search keeps running in the background and notifies you when a match is found.
   - You can stop at any time and resume later from the exact same spot on the **History** tab.
4. **Save your secret phrase.**
   - Once a hit appears, click **Phrase** and write the words down on paper.
   - For **Keeper / My Wallet**, simply import those words in the wallet app (W5 format).
   - For **Telegram Wallet**, there is one extra step — **activating the address** (send 0.05 GRAM to the new address and click **Activate** right inside the app). Full guide: [docs/tg-wallet.md](docs/tg-wallet.md).

![gramvanity — Monitor and verified hit](docs/assets/ui-monitor.png)

---

## How Long Does It Take?

The longer the ending, the longer the search. Each extra character multiplies the average time by roughly **64×**.

Reference times on a modern gaming GPU (e.g. RTX 4070 Ti at 100% power):

| Ending length | Example | Average time |
|---|---|---|
| **4 characters** | `…7777` | ~25 seconds |
| **5 characters** | `…HELLO` | ~30 minutes |
| **6 characters** | `…PASHA1` | ~1–2 days |
| **7 characters** | `…MYNAME7` | ~2–3 months |

> Finding a match is random: it might take 5 minutes or 2 hours. Pausing and resuming tomorrow never loses progress.
>
> **Tip:** 1–2 character endings are very common and barely stand out. For a clean, recognizable address, **5 or more characters** is a good choice.

---

## 4 Security Rules

1. **Keep your secret phrase and `results/` folder private.** Anyone with your words or files from `results/` can access the wallet. Never share them.
2. **Test with a small amount first.** Before moving real funds, import the phrase into your wallet, verify the address character by character, and send a small test transfer.
3. **Write the words on paper and delete the job folder.** After verifying your wallet and backing up the phrase safely, delete the job folder in `results/`.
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

By default, only program files and the shortcut are removed — **your found addresses in `results/` are kept**. To remove everything including user data, pass `-Full` (Windows) or `--full` (Linux).

---

## For Advanced Users & Developers

If you want to run searches from the command line, write advanced patterns, merge checkpoints, or build from source:

- **Web UI reference:** [docs/ui.md](docs/ui.md)
- **Telegram Wallet & activation deep dive:** [docs/tg-wallet.md](docs/tg-wallet.md)
- **CLI usage, pattern syntax, checkpoints & building from source:** [opencl/README.md](opencl/README.md)
- **Architecture & internals:** [docs/architecture.md](docs/architecture.md)
- **Automated dev environment setup:** `tools/setup-dev.ps1` (Windows), `tools/setup-dev-linux.sh` (Linux), and `docker/`

---

## Credits & License

- **Original project:** [necrovolt/seedvanity](https://github.com/necrovolt/seedvanity) ([miutalk](https://t.me/miutalk) & [Vibes 18+](https://t.me/vibes)).
- **This fork:** maintained by **[noxy](https://t.me/pauper)**.
- **Project channel:** [t.me/gramvanity](https://t.me/gramvanity).

Released under the **PolyForm Noncommercial License 1.0.0** ([LICENSE](LICENSE), [NOTICE](NOTICE)) — free for personal, educational, and non-commercial use; commercial use is not permitted. Provided as-is without warranty; you are responsible for verifying every address before using it.
