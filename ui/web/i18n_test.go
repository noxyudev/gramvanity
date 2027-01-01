package web

import (
	"encoding/json"
	"io/fs"
	"os"
	"path/filepath"
	"reflect"
	"regexp"
	"sort"
	"strings"
	"testing"
)

var placeholderRe = regexp.MustCompile(`\{[a-zA-Z0-9_]+\}`)

func extractPlaceholders(s string) []string {
	m := placeholderRe.FindAllString(s, -1)
	sort.Strings(m)
	return m
}

func TestI18nKeyAndPlaceholderParity(t *testing.T) {
	sub := FS()
	enBytes, err := fs.ReadFile(sub, "i18n/en.json")
	if err != nil {
		t.Fatalf("read en.json: %v", err)
	}
	var enMap map[string]string
	if err := json.Unmarshal(enBytes, &enMap); err != nil {
		t.Fatalf("parse en.json: %v", err)
	}
	for k, v := range enMap {
		if v == "" {
			t.Errorf("en.json has empty value for key %q", k)
		}
	}

	expectedLocales := []string{"en", "ru", "uk", "zh-CN", "es", "tr", "pt-BR", "fa", "ar"}
	found, err := fs.Glob(sub, "i18n/*.json")
	if err != nil {
		t.Fatalf("glob i18n/*.json: %v", err)
	}
	foundSet := make(map[string]bool, len(found))
	for _, p := range found {
		foundSet[strings.TrimSuffix(filepath.Base(p), ".json")] = true
	}
	for _, loc := range expectedLocales {
		if !foundSet[loc] {
			t.Errorf("expected embedded i18n/%s.json to exist", loc)
		}
	}

	for _, path := range found {
		name := filepath.Base(path)
		if name == "en.json" {
			continue
		}
		locBytes, err := fs.ReadFile(sub, path)
		if err != nil {
			t.Fatalf("read %s: %v", path, err)
		}
		var locMap map[string]string
		if err := json.Unmarshal(locBytes, &locMap); err != nil {
			t.Fatalf("parse %s: %v", path, err)
		}
		for k, v := range enMap {
			lv, ok := locMap[k]
			if !ok {
				t.Errorf("key %q present in en.json but missing in %s", k, name)
				continue
			}
			ep := extractPlaceholders(v)
			lp := extractPlaceholders(lv)
			if !reflect.DeepEqual(ep, lp) {
				t.Errorf("%s key %q placeholder mismatch: en=%v loc=%v", name, k, ep, lp)
			}
		}
		for k, v := range locMap {
			if v == "" {
				t.Errorf("%s has empty value for key %q", name, k)
			}
			if _, ok := enMap[k]; !ok {
				t.Errorf("key %q present in %s but missing in en.json", k, name)
			}
		}
	}
}

func isJSIdentByte(c byte) bool {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$'
}

func regexCanFollow(prevNonWS byte, prevWord string) bool {
	if prevNonWS == 0 {
		return true
	}
	if prevWord != "" {
		switch prevWord {
		case "return", "case", "throw", "in", "of", "typeof", "void", "delete", "new", "else", "do", "yield", "await":
			return true
		default:
			return false
		}
	}
	switch prevNonWS {
	case ')', ']', '}', '"', '\'', '`':
		return false
	default:
		return true
	}
}

func stripJSComments(src string) string {
	var b strings.Builder
	b.Grow(len(src))
	n := len(src)
	var prevNonWS byte
	var prevWord string
	for i := 0; i < n; i++ {
		c := src[i]
		// String / template literals
		if c == '"' || c == '\'' || c == '`' {
			quote := c
			b.WriteByte(c)
			for i++; i < n; i++ {
				ch := src[i]
				b.WriteByte(ch)
				if ch == '\\' && i+1 < n {
					i++
					b.WriteByte(src[i])
					continue
				}
				if ch == quote {
					break
				}
			}
			prevNonWS = quote
			prevWord = ""
			continue
		}
		// Line comment
		if c == '/' && i+1 < n && src[i+1] == '/' {
			for i < n && src[i] != '\n' {
				i++
			}
			if i < n {
				b.WriteByte('\n')
			}
			continue
		}
		// Block comment
		if c == '/' && i+1 < n && src[i+1] == '*' {
			i += 2
			for i+1 < n && !(src[i] == '*' && src[i+1] == '/') {
				i++
			}
			i++
			continue
		}
		// Regex literal (when `/` cannot be division)
		if c == '/' && regexCanFollow(prevNonWS, prevWord) {
			b.WriteByte(c)
			inClass := false
			for i++; i < n; i++ {
				ch := src[i]
				b.WriteByte(ch)
				if ch == '\\' && i+1 < n {
					i++
					b.WriteByte(src[i])
					continue
				}
				if ch == '[' {
					inClass = true
				} else if ch == ']' {
					inClass = false
				} else if ch == '/' && !inClass {
					break
				} else if ch == '\n' {
					break
				}
			}
			// Consume optional regex flags
			for i+1 < n && ((src[i+1] >= 'a' && src[i+1] <= 'z') || (src[i+1] >= 'A' && src[i+1] <= 'Z')) {
				i++
				b.WriteByte(src[i])
			}
			prevNonWS = ')'
			prevWord = ""
			continue
		}
		if isJSIdentByte(c) {
			start := i
			for i+1 < n && isJSIdentByte(src[i+1]) {
				i++
			}
			word := src[start : i+1]
			b.WriteString(word)
			prevNonWS = src[i]
			prevWord = word
			continue
		}
		b.WriteByte(c)
		if c != ' ' && c != '\t' && c != '\r' && c != '\n' {
			prevNonWS = c
			prevWord = ""
		}
	}
	return b.String()
}

func TestStripJSCommentsHandlesRegexLiterals(t *testing.T) {
	cases := []struct {
		name      string
		src       string
		wantSub   string
		rejectSub string
	}{
		{
			name:      "escaped_slash_in_regex_preserves_rest_of_line",
			src:       `var x = s.replace(/\//g, "\\"); foo.innerHTML = "bad";`,
			wantSub:   `foo.innerHTML`,
			rejectSub: "",
		},
		{
			name:      "quote_in_regex_class_does_not_invert_string_state",
			src:       "var re = /[^\\s;,\"')]+/g;\n// innerHTML in comment\nvar y = eval(z);",
			wantSub:   "eval(z)",
			rejectSub: "innerHTML",
		},
		{
			name:      "slash_inside_char_class_does_not_close_regex",
			src:       `var re = /[\\/]+/g; /* innerHTML */ var u = "https://example.com"; document.write(x);`,
			wantSub:   `document.write(x)`,
			rejectSub: `innerHTML`,
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			got := stripJSComments(tc.src)
			if tc.wantSub != "" && !strings.Contains(got, tc.wantSub) {
				t.Errorf("stripJSComments(%q) = %q, expected to keep %q", tc.src, got, tc.wantSub)
			}
			if tc.rejectSub != "" && strings.Contains(got, tc.rejectSub) {
				t.Errorf("stripJSComments(%q) = %q, expected to strip %q", tc.src, got, tc.rejectSub)
			}
		})
	}
}

// TestWebStrictCSPGuards enforces the strict CSP & DOM invariants from ui/AGENTS.md:
// no innerHTML/outerHTML/insertAdjacentHTML/document.write/eval/new Function in JS,
// and no inline <script>, inline on* handlers, or inline style= attributes in index.html.
func TestWebStrictCSPGuards(t *testing.T) {
	sub := FS()
	jsForbidden := []*regexp.Regexp{
		regexp.MustCompile(`\binnerHTML\b`),
		regexp.MustCompile(`\bouterHTML\b`),
		regexp.MustCompile(`\binsertAdjacentHTML\b`),
		regexp.MustCompile(`\bdocument\.write(?:ln)?\s*\(`),
		regexp.MustCompile(`\beval\s*\(`),
		regexp.MustCompile(`\bnew\s+Function\b`),
		regexp.MustCompile(`\.setAttribute\s*\(\s*["']style["']`),
		regexp.MustCompile(`\bnew\s+DOMParser\b`),
		regexp.MustCompile(`\bcreateContextualFragment\b`),
	}
	for _, name := range []string{"app.js", "theme.js"} {
		raw, err := fs.ReadFile(sub, name)
		if err != nil {
			t.Fatalf("read %s: %v", name, err)
		}
		code := stripJSComments(string(raw))
		for _, re := range jsForbidden {
			if tok := re.FindString(code); tok != "" {
				t.Errorf("%s contains forbidden CSP/DOM construct %q", name, tok)
			}
		}
	}

	htmlBytes, err := fs.ReadFile(sub, "index.html")
	if err != nil {
		t.Fatalf("read index.html: %v", err)
	}
	html := string(htmlBytes)

	scriptRe := regexp.MustCompile(`(?is)<script\b([^>]*)>(.*?)</script>`)
	for _, m := range scriptRe.FindAllStringSubmatch(html, -1) {
		attrs, body := m[1], strings.TrimSpace(m[2])
		if !regexp.MustCompile(`(?i)\bsrc\s*=`).MatchString(attrs) || body != "" {
			t.Errorf("index.html contains inline <script>: attrs=%q body=%q", attrs, body)
		}
	}
	inlineHandlerRe := regexp.MustCompile(`(?i)<[^>]*\bon[a-z]+\s*=`)
	if loc := inlineHandlerRe.FindString(html); loc != "" {
		t.Errorf("index.html contains inline event handler: %q", loc)
	}
	inlineStyleRe := regexp.MustCompile(`(?i)<[^>]*\bstyle\s*=`)
	if loc := inlineStyleRe.FindString(html); loc != "" {
		t.Errorf("index.html contains inline style attribute: %q", loc)
	}
	if regexp.MustCompile(`(?i)<style\b`).MatchString(html) {
		t.Errorf("index.html contains inline <style> block")
	}
}

// TestI18nNoUnusedKeys fails when a key exists in en.json without any reference in index.html,
// app.js, or ui/internal/diag/doctor.go (allowing known dynamic key prefixes).
func TestI18nNoUnusedKeys(t *testing.T) {
	sub := FS()
	enBytes, err := fs.ReadFile(sub, "i18n/en.json")
	if err != nil {
		t.Fatalf("read en.json: %v", err)
	}
	var enMap map[string]string
	if err := json.Unmarshal(enBytes, &enMap); err != nil {
		t.Fatalf("parse en.json: %v", err)
	}
	htmlBytes, err := fs.ReadFile(sub, "index.html")
	if err != nil {
		t.Fatalf("read index.html: %v", err)
	}
	jsBytes, err := fs.ReadFile(sub, "app.js")
	if err != nil {
		t.Fatalf("read app.js: %v", err)
	}
	doctorBytes, err := os.ReadFile(filepath.Join("..", "internal", "diag", "doctor.go"))
	if err != nil {
		t.Fatalf("read doctor.go: %v", err)
	}
	haystack := string(htmlBytes) + "\n" + string(jsBytes) + "\n" + string(doctorBytes)

	dynamicPrefixes := []string{
		"status_",
		"info_",
		"log_term_",
		"doc_check_",
		"doc_status_",
		"env_dep_",
		"notif_perm_",
	}

	var unused []string
	for k := range enMap {
		if strings.Contains(haystack, `"`+k+`"`) || strings.Contains(haystack, `'`+k+`'`) {
			continue
		}
		isDyn := false
		for _, p := range dynamicPrefixes {
			if strings.HasPrefix(k, p) {
				isDyn = true
				break
			}
		}
		if !isDyn {
			unused = append(unused, k)
		}
	}
	sort.Strings(unused)
	if len(unused) > 0 {
		t.Errorf("unused i18n keys in en.json: %v", unused)
	}
}
