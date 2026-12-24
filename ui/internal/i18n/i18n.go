// Package i18n selects English or Russian CLI/server messages for gramvanity-ui.
package i18n

import (
	"os"
	"strings"
)

// Lang holds the active message language ("en" or "ru").
type Lang string

const (
	EN Lang = "en"
	RU Lang = "ru"
)

// Resolve returns Lang from explicit flag, else GRAMVANITY_LANG, else EN.
func Resolve(flagVal string) (Lang, bool) {
	v := strings.TrimSpace(flagVal)
	if v == "" {
		v = strings.TrimSpace(os.Getenv("GRAMVANITY_LANG"))
	}
	if v == "" {
		return EN, true
	}
	switch strings.ToLower(v) {
	case "en":
		return EN, true
	case "ru":
		return RU, true
	default:
		return EN, false
	}
}

// Tr returns en when l == EN, ru when l == RU.
func (l Lang) Tr(en, ru string) string {
	if l == RU {
		return ru
	}
	return en
}
