# Telegram Wallet Mode (`tg-wallet`)

> Language: **English** | [Русский](tg-wallet.ru.md)

**Telegram Wallet (`tg-wallet`)** is the default mode in gramvanity. It finds a 24-word secret
phrase that you can import directly into the built-in Telegram Wallet.

The only difference compared to standard wallets (Keeper / My Wallet) is that **a fresh address
must be activated on the TON network once before importing**. In the **gramvanity** UI, this
takes two clicks — no terminal commands required.

---

## Step-by-Step Guide (Using the UI)

### Step 1. Find your address
1. Open **gramvanity** (from the Start Menu / application launcher, or run `ui/gramvanity-ui.exe`).
2. On the **Search** tab, keep **`tg-wallet`** selected (it is the default).
3. Enter your desired ending (for example, `_gram` or `Money`) and click the start orb.
4. Wait for a hit to appear under **Found addresses** on the **Search** tab (make sure its status is **Verified**).

### Step 2. Fund the new address
A newly found address exists only on paper: to deploy it on chain, it needs a small amount of GRAM to
cover the network fee.

1. On the hit row, click **Activate** (or click the address itself to copy it). The activation modal
   shows the QR code (click it to enlarge full-screen) and the `UQ…` address.
2. Send **0.05 GRAM** to that address from any wallet (technical minimum accepted is **0.03 GRAM**).

> **Note:** the graphical UI works strictly on `mainnet` (the real Telegram Wallet network). If you
> want to test the flow on `testnet` with free test coins, use the CLI `--net testnet` flag
> documented below.

### Step 3. Activate in 2 clicks
1. Inside the **Activate** modal, click **Check balance** — confirm that the balance has arrived and
   the contract state is `uninit` (not deployed yet).
2. Tick the funding confirmation checkbox (`0.05 GRAM`) and click **Activate**.
3. Wait 10–15 seconds and click **Check balance** again — the status should switch to **`active`**,
   and the on-chain key will match the signing key.

> **Security:** when activating through the UI, your secret phrase is never sent over the internet,
> never logged, and never passed on the command line — it is piped directly in memory to the local
> `w5addr` verifier via `stdin`.

### Step 4. Import the 24 words into Telegram Wallet
1. **Important:** if this Telegram account already has a wallet, move **all** of its funds to
   another trusted address first — the steps below replace the current wallet.
2. In gramvanity, click **Phrase** on the hit row.
3. Open the wallet in Telegram (**Money** in the side menu) → tap **⋮** in the top corner →
   **Keys & Backup**.
4. Choose **Delete wallet** → **Add existing**, and enter the 24 words (exact button labels vary
   slightly by Telegram version).
5. Compare the address shown in Telegram with the address in gramvanity — they must match
   **character for character**.
6. Send a small test amount in and out before moving larger funds.
7. Write the 24 words on paper (never in Telegram "Saved Messages") and **delete the job folder**
   from the **History** tab (or manually under `data/jobs/` for UI runs, `results/` for CLI runs).

### Optional: rotating the secret phrase later
You never have to do this — gramvanity runs completely locally, and the found phrase is safe to use
as is. However, if you want Telegram itself to generate a new working phrase (while **keeping your
vanity address**):

1. In Telegram Wallet, open **⋮** → **Keys & Backup**.
2. Choose **Enable Backup**.
3. Choose **Disable Backup** and make sure **Update Secret Phrase** is checked when confirming.
4. Compare the old and new phrases: the last 12 words change, the address stays identical, and the
   old signing half stops signing for the wallet. Write down the new phrase safely.

---

## Choosing a Suffix & Expected Time

Each additional fixed character multiplies the average search time by roughly **64×**. Letter case
matters (`money` and `Money` are different endings) unless **Ignore case** is enabled.

| Suffix | Expected attempts | Estimate (RTX 4070 Ti Super, 100%) |
|---|---|---|
| `gram` (4 chars) | ~16.8 million | ~25 seconds |
| `Money` (5 chars) | ~1.1 billion | ~28 minutes |
| `[_-]gram` (2×5 chars) | ~537 million | ~14 minutes |
| `VANITY` (6 chars) | ~69 billion | ~1.2 days |
| `Mikhail` (7 chars) | ~4.4 trillion | ~2.5 months |

At the default **65%** power setting, times are roughly 60% longer.

- **Recommended length:** 1–2 character endings are very common and barely stand out. **5 or more
  characters** is a practical choice, and 6–7 make the ending genuinely distinctive.
- **Live time estimates** appear automatically in the UI as you type a pattern and calibrate to your
  exact GPU once you run a short benchmark on the **Devices** tab.

---

## Under the Hood (For Developers)

Telegram Wallet runs the **WalletTg** contract behind an immutable **WalletTrampoline** code cell:

```text
code = WalletTrampoline   (JMP to WalletTg code in network config)
data = revision:u8=0 | seqno:u32=0 | subwallet_id:u32 | public_key:256
```

| Network | `subwallet_id` | Address form |
|---|---|---|
| `mainnet` | `0x7FFF7F11` | `UQ…` / `EQ…` |
| `testnet` | `0x7FFF7FFD` | `0Q…` / `kQ…` |

A `tg-wallet` phrase is **not** a single BIP39-24 phrase, but **two independent BIP39-12 phrases**
glued together (each with its own checksum):

- **Words 1–12 ("anchor")** — determine `public_key` in `state_init`, and therefore the address. The
  GPU searches only this half (at full `bip39-12` speed).
- **Words 13–24 ("signing")** — the working key Telegram Wallet signs with. They do not affect the
  address; in deterministic mode they are derived from the secret search key via HMAC domain
  `DETSIGN`.
- Both halves are checked against the TON "basic seed" rule so no wallet can misinterpret the words
  as a standard TON mnemonic.

During activation, `w5addr activate --send` broadcasts a single external message that:
1. deploys `WalletTrampoline` + `WalletTg` with the anchor key (words 1–12);
2. rotates the on-chain key to the signing half (`ChangePublicKeyRequestE`, words 13–24) with a
   signature proving control of both halves.

After activation the anchor key can no longer sign transactions, but **all 24 words remain an
indivisible phrase** — always back up all 24 words together.

---

## Command-Line Activation (CLI)

If you use the CLI without the UI, run these commands from `opencl/` (on Linux, replace
`.\\gramvanity.exe` and `..\\verify-go\\w5addr.exe` with `./gramvanity` and `../verify-go/w5addr`):

```sh
# 1. Search (deterministic and resumable by default)
.\\gramvanity.exe --mode tg-wallet --suffix "[_-]gram"

# 2. Check balance and on-chain status (pipes the phrase via stdin without shell history exposure)
.\\gramvanity.exe --reveal ../results/job-<timestamp>/job.checkpoint <index> | ..\\verify-go\\w5addr.exe activate --phrase - --check

# 3. After funding (send 0.05 GRAM; >= 0.03 GRAM minimum) — activate
.\\gramvanity.exe --reveal ../results/job-<timestamp>/job.checkpoint <index> | ..\\verify-go\\w5addr.exe activate --phrase - --send
```

For `testnet`, add `--net testnet` to both commands. If the address is already active, `w5addr`
refuses to double-activate and prints the current on-chain state.
