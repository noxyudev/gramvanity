// EN: Parity tests for the Go port of verify/tg-activate.mjs.
// RU: Тесты паритета для порта verify/tg-activate.mjs на Go.
//
// EN: The expected values below were produced by the JavaScript tool with a fixed phrase, seqno,
// EN: validUntil and account state, using @ton/core + bip39 + ed25519-hd-key + tweetnacl. They pin
// EN: key derivation, the rotation/request layout and both signatures. The whole external message is
// EN: compared by root hash, which covers the complete cell graph and therefore every bit a validator
// EN: sees (the BoC container flags themselves do not affect the message).
// RU: Ожидаемые значения ниже получены инструментом на JavaScript с фиксированной фразой, seqno,
// RU: validUntil и состоянием аккаунта, через @ton/core + bip39 + ed25519-hd-key + tweetnacl. Они
// RU: фиксируют вывод ключей, раскладку запроса/смены ключа и обе подписи. Всё внешнее сообщение
// RU: сравнивается по корневому хешу, который покрывает весь граф ячеек, а значит и каждый бит,
// RU: видимый валидатору (флаги контейнера BoC на само сообщение не влияют).
package main

import (
	"bytes"
	"crypto/ed25519"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"math"
	"math/big"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"github.com/tyler-smith/go-bip39"
	"github.com/xssnick/tonutils-go/ton/wallet"
	"github.com/xssnick/tonutils-go/tvm/cell"
)

// EN: Two independent valid BIP39-12 halves (throwaway: never fund this phrase).
// RU: Две независимые корректные половины BIP39-12 (одноразовые: не пополняйте эту фразу).
const tgTestPhrase = "abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about " +
	"legal winner thank year wave sausage worth useful legal winner thank yellow"

const (
	tgTestAnchorPub  = "7952e94118f34607c75e23258dd9220d66ccac5a3ee074125c25068e8107bfbf"
	tgTestSigningPub = "434908c4c092113fcced4eec061b09c02b7b8934a9ca555e2032505aab7558ea"
	tgTestMainnetUQ  = "UQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmKz_L"
	tgTestMainnetEQ  = "EQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmK2IO"
	tgTestTestnetUQ  = "0QC41OIkrSNrd0hhRjqVKzUm-1luBAivADU423xoOxelSnT3"
	tgTestTestnetEQ  = "kQC41OIkrSNrd0hhRjqVKzUm-1luBAivADU423xoOxelSiky"

	tgTestBOCMainnetInactive = "te6cckECBwEAAUkAAkWIAfDu1Odfy3EecOuBzvOw9dg/daLUGciSh4W/8YUBmMxWHgEEAgE0AgMAMP8AIJgh10mDCLnyQN+Ahfgz0O0eIO1T2QBSAAAAAAB//38ReVLpQRjzRgfHXiMljdkiDWbMrFo+4HQSXCUGjoEHv78C4EPCsZdW6nqGQD7Y8vI1aduxSyIhyLHKukrG6waQQp92yvM8KgJBo7f0Uk1mnGif5FPA8DiA4Lp6sTB8rbD46gD7upnIf/9/EWVT8QAAAAAAQ0kIxMCSET/M7U7sBhsJwCt7iTSpylVeIDJQWqt1WOoFBgCAAiI/19gCwHlLsdVTvPXbqpDuuaZwY4UfuAGAY4qU22E2+BRas2pyUaPNc53eK8Jf0ZNb8k8nQrFIkMcn66PdAQBAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAQFkK8"
	tgTestBOCMainnetActive   = "te6cckEBBAEA/gABRYgB8O7U51/LcR5w64HO87D12D91otQZyJKHhb/xhQGYzFYMAQLgwpvypM/z/8ph0RdDmztUXWStlLFnwT6usGQ1uGIleQW/LA2Zvgror5Z8+pXVcKzJhH4M+XVSMbwd8mdZiRieDvu6mch//38RZVPxAAAAAAdDSQjEwJIRP8ztTuwGGwnAK3uJNKnKVV4gMlBaq3VY6gIDAIACIj/X2ALAeUux1VO89duqkO65pnBjhR+4AYBjipTbYTb4FFqzanJRo81znd4rwl/Rk1vyTydCsUiQxyfro90BAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAANVjQO4="
	tgTestBOCTestnetActive   = "te6cckEBBAEA/gABRYgBcanESVpG1u6Qwox1KlZqTfay3AgRXgBqcbb40HYvSpQMAQLgt4MfeDgu6S3TpR+PnHBPo4lXx/elG1azjRxITZL2Pl+vkrXjYoHzuEFX699JskpDfqm9l6VvHMHw5q55nTtZB/u6mch//3/9ZVPxAAAAAAVDSQjEwJIRP8ztTuwGGwnAK3uJNKnKVV4gMlBaq3VY6gIDAIA8v2bOFykNe5TNhkRDb+6Nr1RoPNgD3vhb/PbBbR9StQtMESsk/cx7+8SO+MDqEI3jVQAuIZ5xv1EoJTusXQQMAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAOnDjII="
)

func tgTestKeys(t *testing.T) (ed25519.PrivateKey, ed25519.PrivateKey) {
	t.Helper()
	words := splitWords(tgTestPhrase)
	anchor, signing := words[:12], words[12:]
	a, err := tgKeyOf(anchor)
	if err != nil {
		t.Fatalf("anchor key: %v", err)
	}
	s, err := tgKeyOf(signing)
	if err != nil {
		t.Fatalf("signing key: %v", err)
	}
	if got := hex.EncodeToString(a.Public().(ed25519.PublicKey)); got != tgTestAnchorPub {
		t.Fatalf("anchor public key = %s, want %s", got, tgTestAnchorPub)
	}
	if got := hex.EncodeToString(s.Public().(ed25519.PublicKey)); got != tgTestSigningPub {
		t.Fatalf("signing public key = %s, want %s", got, tgTestSigningPub)
	}
	return a, s
}

func splitWords(s string) []string { return strings.Fields(s) }

func TestTgActivateParity(t *testing.T) {
	anchorPriv, signingPriv := tgTestKeys(t)

	cases := []struct {
		name       string
		testnet    bool
		active     bool
		seqno      uint32
		validUntil uint32
		uq, eq     string
		boc        string
	}{
		{"mainnet-uninitialized", false, false, 0, 1700000000, tgTestMainnetUQ, tgTestMainnetEQ, tgTestBOCMainnetInactive},
		{"mainnet-active", false, true, 7, 1700000000, tgTestMainnetUQ, tgTestMainnetEQ, tgTestBOCMainnetActive},
		{"testnet-active", true, true, 5, 1700000000, tgTestTestnetUQ, tgTestTestnetEQ, tgTestBOCTestnetActive},
	}
	for _, c := range cases {
		t.Run(c.name, func(t *testing.T) {
			net := tgNetworks["mainnet"]
			if c.testnet {
				net = tgNetworks["testnet"]
			}
			addr, uq, eq, err := tgAddress(anchorPriv.Public().(ed25519.PublicKey), net.testnet)
			if err != nil {
				t.Fatalf("address: %v", err)
			}
			if uq != c.uq || eq != c.eq {
				t.Fatalf("address = %s / %s, want %s / %s", uq, eq, c.uq, c.eq)
			}
			boc, err := tgBuildSignedMessage(anchorPriv, signingPriv, addr, net.subwallet, c.active, c.seqno, c.validUntil)
			if err != nil {
				t.Fatalf("build message: %v", err)
			}
			// EN: The BoC cell order is serializer-specific, but the root hash covers the whole
			// EN: reachable cell graph, so equal hashes mean a byte-identical message.
			// RU: Порядок ячеек в BoC зависит от сериализатора, но корневой хеш покрывает весь
			// RU: достижимый граф ячеек, поэтому равные хеши означают побайтово одинаковое сообщение.
			got, want := tgBOCRootHash(t, boc), tgBOCRootHash(t, c.boc)
			if !bytes.Equal(got, want) {
				t.Fatalf("message hash mismatch\n got: %x\nwant: %x", got, want)
			}
		})
	}
}

func tgBOCRootHash(t *testing.T, boc string) []byte {
	t.Helper()
	raw, err := base64.StdEncoding.DecodeString(boc)
	if err != nil {
		t.Fatalf("decode BoC: %v", err)
	}
	c, err := cell.FromBOC(raw)
	if err != nil {
		t.Fatalf("parse BoC: %v", err)
	}
	return c.Hash()
}

func TestTgCheckMatchesActivation(t *testing.T) {
	out := tgCheck(splitWords(tgTestPhrase), "mainnet")
	if err, ok := out["error"]; ok {
		t.Fatalf("tgCheck: %v", err)
	}
	if out["pub"] != tgTestAnchorPub {
		t.Fatalf("tgCheck pub = %v, want %s", out["pub"], tgTestAnchorPub)
	}
	if out["signpub"] != tgTestSigningPub {
		t.Fatalf("tgCheck signpub = %v, want %s", out["signpub"], tgTestSigningPub)
	}
	if out["uq"] != tgTestMainnetUQ || out["eq"] != tgTestMainnetEQ {
		t.Fatalf("tgCheck address = %v / %v", out["uq"], out["eq"])
	}
}

// EN: runActivateCapture runs runActivate with stderr swapped for a pipe, so the argument
// EN: validation paths can be asserted without touching the network.
// RU: runActivateCapture запускает runActivate, подменив stderr на канал, чтобы проверять
// RU: валидацию аргументов без обращения к сети.
func runActivateCapture(args []string) (int, string) {
	old := os.Stderr
	r, w, err := os.Pipe()
	if err != nil {
		return -1, ""
	}
	os.Stderr = w
	code := runActivate(args)
	w.Close()
	os.Stderr = old
	out, _ := io.ReadAll(r)
	r.Close()
	return code, string(out)
}

func TestTgActivateValidForRange(t *testing.T) {
	// EN: Values outside 1..604800 are rejected during the argument scan, before any network use.
	// RU: Значения вне 1..604800 отклоняются при разборе аргументов, до любого обращения к сети.
	for _, bad := range []string{"0", "-1", "604801", "9999999999", "abc"} {
		code, msg := runActivateCapture([]string{"--valid-for", bad})
		if code == 0 || !strings.Contains(msg, "--valid-for") {
			t.Fatalf("--valid-for %q: exit code %d, stderr %q", bad, code, msg)
		}
	}
	// EN: Boundary values pass the argument scan: with no phrase the run fails later, on the
	// EN: missing phrase — which also proves nothing else was validated before that point.
	// RU: Граничные значения проходят разбор аргументов: без фразы запуск падает позже —
	// RU: на отсутствующей фразе, что также доказывает, что до этого момента ничего не выполнялось.
	for _, good := range []string{"1", "300", "604800"} {
		code, msg := runActivateCapture([]string{"--valid-for", good})
		if code == 0 || !strings.Contains(msg, "pass the phrase") {
			t.Fatalf("--valid-for %q accepted but: exit code %d, stderr %q", good, code, msg)
		}
	}
}

func TestTgParseBalance(t *testing.T) {
	// EN: A valid balance parses; an unreadable one is an error, never a silent zero.
	// RU: Корректный баланс разбирается; неразбираемый — ошибка, но никогда молчаливый ноль.
	n, err := tgParseBalance("123456789")
	if err != nil || n == nil || n.String() != "123456789" {
		t.Fatalf("tgParseBalance(\"123456789\") = %v, %v", n, err)
	}
	n, err = tgParseBalance(" 42 ")
	if err != nil || n == nil || n.String() != "42" {
		t.Fatalf("tgParseBalance(\" 42 \") = %v, %v", n, err)
	}
	for _, bad := range []string{"", "none", "0x10", "1.5"} {
		if n, err := tgParseBalance(bad); err == nil || n != nil {
			t.Fatalf("tgParseBalance(%q) = %v, nil error; want an error", bad, n)
		}
	}
}

func TestVerifyLineStrictModeAndNet(t *testing.T) {
	decode := func(b []byte) map[string]any {
		t.Helper()
		var m map[string]any
		if err := json.Unmarshal(b, &m); err != nil {
			t.Fatalf("invalid json %q: %v", string(b), err)
		}
		return m
	}

	// Valid default (w5), explicit w5+mainnet, tg mainnet, tg testnet, and malformed JSON.
	w5Words := "abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about"
	w5Req, _ := json.Marshal(map[string]string{"words": w5Words})
	if m := decode(verifyLine(w5Req)); m["error"] != nil || m["as"] != "bip39" {
		t.Fatalf("default w5: %+v", m)
	}
	w5ExpReq, _ := json.Marshal(map[string]string{"words": w5Words, "mode": "w5", "net": "mainnet"})
	if m := decode(verifyLine(w5ExpReq)); m["error"] != nil || m["as"] != "bip39" {
		t.Fatalf("explicit w5+mainnet: %+v", m)
	}
	tgMainReq, _ := json.Marshal(map[string]string{"words": tgTestPhrase, "mode": "tg", "net": "mainnet"})
	if m := decode(verifyLine(tgMainReq)); m["error"] != nil || m["uq"] != tgTestMainnetUQ {
		t.Fatalf("tg mainnet: %+v", m)
	}
	tgReq, _ := json.Marshal(map[string]string{"words": tgTestPhrase, "mode": "tg", "net": "testnet"})
	tgResp := decode(verifyLine(tgReq))
	if tgResp["error"] != nil || tgResp["uq"] != tgTestTestnetUQ {
		t.Fatalf("tg testnet: %+v", tgResp)
	}
	if _, hasSignTon := tgResp["signTonValid"]; !hasSignTon {
		t.Fatalf("tg 24-word response missing signTonValid: %+v", tgResp)
	}
	if m := decode(verifyLine([]byte("{not-json"))); m["error"] != "bad json" {
		t.Fatalf("bad json: got %+v", m)
	}

	// Unknown mode or net must return an explicit JSON error (never silent fallback).
	for _, tc := range []struct {
		name string
		req  map[string]string
		want string
	}{
		{"bogus_mode", map[string]string{"words": tgTestPhrase, "mode": "bogus_mode"}, "unsupported mode"},
		{"bogus_net_w5", map[string]string{"words": tgTestPhrase, "net": "bogus_net"}, "unsupported net"},
		{"bogus_net_tg", map[string]string{"words": tgTestPhrase, "mode": "tg", "net": "devnet"}, "unsupported net"},
		{"w5_testnet", map[string]string{"words": tgTestPhrase, "mode": "w5", "net": "testnet"}, "testnet is only supported"},
		{"default_mode_testnet", map[string]string{"words": tgTestPhrase, "net": "testnet"}, "testnet is only supported"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			b, _ := json.Marshal(tc.req)
			m := decode(verifyLine(b))
			errStr, _ := m["error"].(string)
			if !strings.Contains(errStr, tc.want) {
				t.Fatalf("%s: got %+v, want error containing %q", tc.name, m, tc.want)
			}
		})
	}
}

func TestTgCheckTonValidBothHalvesAnd12Word(t *testing.T) {
	// Deterministically locate one throwaway 12-word BIP39 half that also satisfies TON seed check.
	var tonValidHalf []string
	var ent [16]byte
	for i := 0; i < 4096; i++ {
		ent[14] = byte(i >> 8)
		ent[15] = byte(i)
		phrase, err := bip39.NewMnemonic(ent[:])
		if err != nil {
			t.Fatal(err)
		}
		ws := strings.Fields(phrase)
		if k, err := wallet.SeedToPrivateKeyWithOptions(ws); err == nil {
			clear(k)
			tonValidHalf = ws
			break
		}
	}
	if len(tonValidHalf) != 12 {
		t.Fatal("failed to find deterministic TON-valid 12-word BIP39 half")
	}
	nonTonHalf := splitWords(tgTestPhrase)[:12]

	// 1. TON-valid signing half only -> tonValid=true, signTonValid=true.
	r1 := tgCheck(append(append([]string(nil), nonTonHalf...), tonValidHalf...), "mainnet")
	if r1["tonValid"] != true || r1["signTonValid"] != true {
		t.Fatalf("TON-valid signing half: got tonValid=%v signTonValid=%v", r1["tonValid"], r1["signTonValid"])
	}
	// 2. TON-valid anchor half only -> tonValid=true, signTonValid=false.
	r2 := tgCheck(append(append([]string(nil), tonValidHalf...), nonTonHalf...), "mainnet")
	if r2["tonValid"] != true || r2["signTonValid"] != false {
		t.Fatalf("TON-valid anchor half: got tonValid=%v signTonValid=%v", r2["tonValid"], r2["signTonValid"])
	}
	// 3. 12-word anchor-only phrase -> signTonValid omitted.
	r3 := tgCheck(nonTonHalf, "mainnet")
	if _, has := r3["signTonValid"]; has {
		t.Fatalf("12-word tgCheck must omit signTonValid, got %+v", r3)
	}
}

type errReader struct{}

func (errReader) Read([]byte) (int, error) { return 0, errors.New("boom-io") }

func TestRunVerifyScannerErrors(t *testing.T) {
	var out bytes.Buffer
	// 1. Overlong line (> 1 MiB scanner buffer) returns bufio.ErrTooLong.
	huge := strings.NewReader(strings.Repeat("x", (1<<20)+16) + "\n")
	if err := runVerify(huge, &out); err == nil {
		t.Fatal("expected scanner error on >1 MiB line, got nil")
	}
	// 2. Underlying reader I/O error propagates.
	if err := runVerify(errReader{}, &out); err == nil || !strings.Contains(err.Error(), "boom-io") {
		t.Fatalf("expected boom-io error, got %v", err)
	}
}

func TestTgParseSeqnoBounds(t *testing.T) {
	if v, err := tgParseSeqno(big.NewInt(0)); err != nil || v != 0 {
		t.Fatalf("seqno 0: got %d, %v", v, err)
	}
	if v, err := tgParseSeqno(big.NewInt(math.MaxUint32)); err != nil || v != math.MaxUint32 {
		t.Fatalf("seqno MaxUint32: got %d, %v", v, err)
	}
	over64 := new(big.Int).Lsh(big.NewInt(1), 80)
	for _, bad := range []*big.Int{nil, big.NewInt(-1), big.NewInt(math.MaxUint32 + 1), over64} {
		if v, err := tgParseSeqno(bad); err == nil {
			t.Fatalf("seqno %v: expected error, got %d", bad, v)
		}
	}
}

func TestTgActivateConflictingFlagsAndExplorerURL(t *testing.T) {
	if code, msg := runActivateCapture([]string{"--phrase", tgTestPhrase, "--hit", "hit.txt"}); code == 0 || !strings.Contains(msg, "--phrase and --hit") {
		t.Fatalf("--phrase + --hit: code=%d stderr=%q", code, msg)
	}
	if code, msg := runActivateCapture([]string{"--phrase", "", "--hit", "hit.txt"}); code == 0 || !strings.Contains(msg, "--phrase and --hit") {
		t.Fatalf("empty --phrase + --hit: code=%d stderr=%q", code, msg)
	}
	if code, msg := runActivateCapture([]string{"--phrase", tgTestPhrase, "--check", "--send"}); code == 0 || !strings.Contains(msg, "--check and --send") {
		t.Fatalf("--check + --send: code=%d stderr=%q", code, msg)
	}
	if code, msg := runActivateCapture([]string{"--phrase"}); code == 0 || !strings.Contains(msg, "missing value") {
		t.Fatalf("missing --phrase value: code=%d stderr=%q", code, msg)
	}
	if got := tgExplorerURL(false, tgTestMainnetUQ); got != "https://tonviewer.com/"+tgTestMainnetUQ {
		t.Fatalf("mainnet explorer URL = %q", got)
	}
	if got := tgExplorerURL(true, tgTestTestnetUQ); got != "https://testnet.tonviewer.com/"+tgTestTestnetUQ {
		t.Fatalf("testnet explorer URL = %q", got)
	}
}

func TestTonClientRetriesBodyLimitAndTimeout(t *testing.T) {
	noDelay := func(int) time.Duration { return 0 }

	// 1. Retries transient 502/503/504/429 and succeeds on 200.
	t.Run("transient_retries_succeed", func(t *testing.T) {
		statuses := []int{http.StatusBadGateway, http.StatusServiceUnavailable, http.StatusGatewayTimeout, http.StatusTooManyRequests, http.StatusOK}
		var calls atomic.Int32
		srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			idx := int(calls.Add(1)) - 1
			if idx >= len(statuses) {
				idx = len(statuses) - 1
			}
			w.WriteHeader(statuses[idx])
			if statuses[idx] == http.StatusOK {
				_, _ = w.Write([]byte(`{"ok":true,"result":{"state":"uninitialized","balance":"0","code":""}}`))
			}
		}))
		defer srv.Close()
		rpc := &tgRPC{base: srv.URL, http: srv.Client(), retryDelay: noDelay}
		st, err := rpc.state(tgTestMainnetUQ)
		if err != nil {
			t.Fatalf("expected retry success, got err: %v", err)
		}
		if st.State != "uninitialized" || calls.Load() != 5 {
			t.Fatalf("got state=%+v calls=%d, want uninitialized & 5", st, calls.Load())
		}
	})

	// 2. Persistent 503 fails after exhausting retries (6 total attempts: 0..5).
	t.Run("persistent_503_fails", func(t *testing.T) {
		var calls atomic.Int32
		srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			calls.Add(1)
			w.WriteHeader(http.StatusServiceUnavailable)
		}))
		defer srv.Close()
		rpc := &tgRPC{base: srv.URL, http: srv.Client(), retryDelay: noDelay}
		if _, err := rpc.state(tgTestMainnetUQ); err == nil || !strings.Contains(err.Error(), "HTTP 503") {
			t.Fatalf("expected HTTP 503 error, got: %v", err)
		}
		if calls.Load() != 6 {
			t.Fatalf("expected 6 attempts, got %d", calls.Load())
		}
	})

	// 3. POST retry (sendBoc) preserves JSON body intact across retries.
	t.Run("post_retry_preserves_body", func(t *testing.T) {
		var calls atomic.Int32
		srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			n := calls.Add(1)
			b, _ := io.ReadAll(r.Body)
			if !strings.Contains(string(b), `"boc":"TESTBOC"`) {
				w.WriteHeader(http.StatusBadRequest)
				return
			}
			if n < 3 {
				w.WriteHeader(http.StatusBadGateway)
				return
			}
			w.WriteHeader(http.StatusOK)
			_, _ = w.Write([]byte(`{"ok":true,"result":{}}`))
		}))
		defer srv.Close()
		rpc := &tgRPC{base: srv.URL, http: srv.Client(), retryDelay: noDelay}
		if err := rpc.sendBoc("TESTBOC"); err != nil {
			t.Fatalf("POST retry failed: %v", err)
		}
		if calls.Load() != 3 {
			t.Fatalf("expected 3 POST attempts, got %d", calls.Load())
		}
	})

	// 4. Exact 8 MiB body is accepted, while 8 MiB + 1 byte is rejected cleanly.
	t.Run("exact_limit_and_oversized_body", func(t *testing.T) {
		prefix := `{"ok":true,"result":{"state":"uninitialized","balance":"0","code":"`
		suffix := `"}}`
		padLen := maxRPCResponseBytes - len(prefix) - len(suffix)
		exactPayload := prefix + strings.Repeat("A", padLen) + suffix
		if len(exactPayload) != maxRPCResponseBytes {
			t.Fatalf("exactPayload len=%d, want %d", len(exactPayload), maxRPCResponseBytes)
		}
		srvExact := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			w.WriteHeader(http.StatusOK)
			_, _ = w.Write([]byte(exactPayload))
		}))
		defer srvExact.Close()
		rpcExact := &tgRPC{base: srvExact.URL, http: srvExact.Client(), retryDelay: noDelay}
		if st, err := rpcExact.state(tgTestMainnetUQ); err != nil || st.State != "uninitialized" {
			t.Fatalf("exact 8 MiB body should succeed: st=%+v err=%v", st, err)
		}

		srvOver := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			w.WriteHeader(http.StatusOK)
			_, _ = w.Write([]byte(exactPayload))
			_, _ = w.Write([]byte(" "))
		}))
		defer srvOver.Close()
		rpcOver := &tgRPC{base: srvOver.URL, http: srvOver.Client(), retryDelay: noDelay}
		if _, err := rpcOver.state(tgTestMainnetUQ); err == nil || !strings.Contains(err.Error(), "exceeds") {
			t.Fatalf("expected body limit error on 8 MiB + 1, got: %v", err)
		}
	})

	// 5. Client timeout surfaces cleanly.
	t.Run("client_timeout", func(t *testing.T) {
		done := make(chan struct{})
		srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			select {
			case <-done:
			case <-r.Context().Done():
			}
		}))
		defer func() { close(done); srv.Close() }()
		rpc := &tgRPC{base: srv.URL, http: &http.Client{Timeout: 80 * time.Millisecond}, retryDelay: noDelay}
		if _, err := rpc.state(tgTestMainnetUQ); err == nil {
			t.Fatal("expected timeout error, got nil")
		}
	})
}

func TestTgActivateBalanceThreshold(t *testing.T) {
	if tgMinBalance != 30_000_000 {
		t.Fatalf("tgMinBalance = %d, want 30000000 (0.03 GRAM)", tgMinBalance)
	}
	if tgRecommendedBal != 50_000_000 {
		t.Fatalf("tgRecommendedBal = %d, want 50000000 (0.05 GRAM)", tgRecommendedBal)
	}
	for _, low := range []*big.Int{nil, big.NewInt(-1), big.NewInt(0), big.NewInt(20_000_000), big.NewInt(29_999_999)} {
		msg := tgBalanceError(low, tgTestMainnetUQ, false)
		if msg == "" || !strings.Contains(msg, "0.03 GRAM") || !strings.Contains(msg, "0.05 GRAM") {
			t.Fatalf("low balance %v: got %q, want error mentioning 0.03 GRAM and 0.05 GRAM", low, msg)
		}
	}
	if msg := tgBalanceError(big.NewInt(0), tgTestTestnetUQ, true); !strings.Contains(msg, "testgiver_ton_bot") {
		t.Fatalf("testnet low balance error should mention faucet, got %q", msg)
	}
	for _, okBal := range []*big.Int{big.NewInt(30_000_000), big.NewInt(49_999_999), big.NewInt(50_000_000)} {
		if msg := tgBalanceError(okBal, tgTestMainnetUQ, false); msg != "" {
			t.Fatalf("sufficient balance %v: unexpected error %q", okBal, msg)
		}
	}
}
