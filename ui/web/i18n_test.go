package web

import (
	"encoding/json"
	"io/fs"
	"reflect"
	"regexp"
	"sort"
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
	ruBytes, err := fs.ReadFile(sub, "i18n/ru.json")
	if err != nil {
		t.Fatalf("read ru.json: %v", err)
	}
	var enMap, ruMap map[string]string
	if err := json.Unmarshal(enBytes, &enMap); err != nil {
		t.Fatalf("parse en.json: %v", err)
	}
	if err := json.Unmarshal(ruBytes, &ruMap); err != nil {
		t.Fatalf("parse ru.json: %v", err)
	}
	for k, v := range enMap {
		if v == "" {
			t.Errorf("en.json has empty value for key %q", k)
		}
		rv, ok := ruMap[k]
		if !ok {
			t.Errorf("key %q present in en.json but missing in ru.json", k)
			continue
		}
		ep := extractPlaceholders(v)
		rp := extractPlaceholders(rv)
		if !reflect.DeepEqual(ep, rp) {
			t.Errorf("key %q placeholder mismatch: en=%v ru=%v", k, ep, rp)
		}
	}
	for k, v := range ruMap {
		if v == "" {
			t.Errorf("ru.json has empty value for key %q", k)
		}
		if _, ok := enMap[k]; !ok {
			t.Errorf("key %q present in ru.json but missing in en.json", k)
		}
	}
}
