package lock

import (
	"strconv"
	"strings"
)

// ParseProcStat parses a Linux /proc/<pid>/stat line starting after the last ')'
// so process names containing spaces or parentheses cannot shift field indices.
// Returns (stateByte, starttimeString, pgid, ok).
func ParseProcStat(raw string) (byte, string, int, bool) {
	rp := strings.LastIndexByte(raw, ')')
	if rp < 0 || rp+2 >= len(raw) {
		return 0, "", 0, false
	}
	fields := strings.Fields(raw[rp+2:])
	// After ") ", field[0] is state (field 3), field[2] is pgrp (field 5), field[19] is starttime (field 22).
	if len(fields) < 20 || len(fields[0]) == 0 {
		return 0, "", 0, false
	}
	pgid, _ := strconv.Atoi(fields[2])
	return fields[0][0], fields[19], pgid, true
}
