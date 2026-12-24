package qr

import (
	"bytes"
	"image/png"
	"testing"
)

const sampleUQ = "UQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmKz_L"
const sampleEQ = "EQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmK8i8"

func TestValidateQRTextAllowsOnlyAddressesAndTransfers(t *testing.T) {
	valid := []string{
		sampleUQ,
		sampleEQ,
		"0QD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmKz_L",
		"kQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmK8i8",
		"ton://transfer/" + sampleUQ,
		"ton://transfer/" + sampleUQ + "?amount=100000000",
	}
	for _, s := range valid {
		if err := ValidateQRText(s); err != nil {
			t.Errorf("expected valid QR text %q, got error: %v", s, err)
		}
	}

	invalid := []string{
		"",
		"abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about",
		"https://example.com/" + sampleUQ,
		sampleUQ + " extra",
		"UQshort",
		"XXD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmKz_L",
	}
	for _, s := range invalid {
		if err := ValidateQRText(s); err == nil {
			t.Errorf("expected invalid QR text %q to be rejected", s)
		}
	}
}

func TestEncodeMatrixAndPNG(t *testing.T) {
	m, err := Encode(sampleUQ)
	if err != nil {
		t.Fatalf("Encode(%q): %v", sampleUQ, err)
	}
	// 48-byte address + 2-byte overhead = 50 bytes -> Version 4 (33x33) in ECC-M.
	if m.Version != 4 || m.Size != 33 {
		t.Fatalf("unexpected version/size for 48-char address: v=%d size=%d", m.Version, m.Size)
	}
	// Verify top-left finder pattern center (3,3) is dark and ring at dist=2 is light.
	if !m.Modules[3][3] || m.Modules[1][3] || !m.Modules[0][0] {
		t.Fatal("finder pattern verification failed")
	}

	raw, err := EncodePNG("ton://transfer/"+sampleUQ, 256)
	if err != nil {
		t.Fatalf("EncodePNG: %v", err)
	}
	img, err := png.Decode(bytes.NewReader(raw))
	if err != nil {
		t.Fatalf("png.Decode: %v", err)
	}
	b := img.Bounds()
	if b.Dx() != 256 || b.Dy() != 256 {
		t.Fatalf("expected 256x256 PNG, got %dx%d", b.Dx(), b.Dy())
	}
	// Top-left corner pixel must be white (quiet zone).
	r, g, bl, _ := img.At(0, 0).RGBA()
	if r != 0xffff || g != 0xffff || bl != 0xffff {
		t.Fatalf("expected white quiet zone at (0,0), got (%d,%d,%d)", r, g, bl)
	}
}

func TestReedSolomonZeroSyndrome(t *testing.T) {
	// Verify RS generator produces codewords whose remainder modulo generator is all zeros.
	data := []byte("gramvanity-rs-check-1234567890")
	gen := rsGenerator(18)
	ecc := rsRemainder(data, gen)
	full := append(append([]byte{}, data...), ecc...)
	syn := rsRemainder(full, gen)
	for i, b := range syn {
		if b != 0 {
			t.Fatalf("non-zero RS syndrome at byte %d: %d", i, b)
		}
	}
}
