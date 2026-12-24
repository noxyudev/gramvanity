// Package qr implements a self-contained, zero-dependency ISO/IEC 18004 QR Code
// PNG encoder (Byte mode, ECC level M, versions 1..6) strictly restricted to
// TON addresses and ton://transfer/ links — never seed phrases.
package qr

import (
	"bytes"
	"errors"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"regexp"
	"strings"
)

var (
	tonAddrRe     = regexp.MustCompile(`^(UQ|EQ|0Q|kQ)[A-Za-z0-9_-]{46}$`)
	tonTransferRe = regexp.MustCompile(`^ton://transfer/(UQ|EQ|0Q|kQ)[A-Za-z0-9_-]{46}(\?[A-Za-z0-9_=&.%-]{1,64})?$`)
)

// ValidateQRText enforces plan section 12: QR generation is ONLY allowed for
// valid 48-char TON addresses or ton://transfer/<addr> links — never phrases.
func ValidateQRText(text string) error {
	text = strings.TrimSpace(text)
	if text == "" {
		return errors.New("empty QR text")
	}
	if strings.ContainsAny(text, " \t\r\n") {
		return errors.New("QR text must not contain whitespace (seed phrases are forbidden)")
	}
	if tonAddrRe.MatchString(text) || tonTransferRe.MatchString(text) {
		return nil
	}
	return errors.New("QR text must be a valid TON address (UQ/EQ/0Q/kQ) or ton://transfer/ URI")
}

// versionSpec holds ISO/IEC 18004 parameters for ECC Level M, versions 1..6.
type versionSpec struct {
	version    int
	size       int
	dataBytes  int
	eccPerBlk  int
	numBlocks  int
	alignCoord []int
}

var specsM = []versionSpec{
	{version: 1, size: 21, dataBytes: 16, eccPerBlk: 10, numBlocks: 1, alignCoord: nil},
	{version: 2, size: 25, dataBytes: 28, eccPerBlk: 16, numBlocks: 1, alignCoord: []int{6, 18}},
	{version: 3, size: 29, dataBytes: 44, eccPerBlk: 26, numBlocks: 1, alignCoord: []int{6, 22}},
	{version: 4, size: 33, dataBytes: 64, eccPerBlk: 18, numBlocks: 2, alignCoord: []int{6, 26}},
	{version: 5, size: 37, dataBytes: 86, eccPerBlk: 24, numBlocks: 2, alignCoord: []int{6, 30}},
	{version: 6, size: 41, dataBytes: 108, eccPerBlk: 16, numBlocks: 4, alignCoord: []int{6, 34}},
}

// Matrix represents a QR code boolean grid (true = dark module).
type Matrix struct {
	Version int
	Size    int
	Modules [][]bool
}

// Encode validates text and builds a standard QR Code matrix (Byte mode, ECC Level M).
func Encode(text string) (*Matrix, error) {
	text = strings.TrimSpace(text)
	if err := ValidateQRText(text); err != nil {
		return nil, err
	}
	return encodeRawByteM([]byte(text))
}

func encodeRawByteM(payload []byte) (*Matrix, error) {
	// Byte mode overhead for versions 1..9: 4-bit mode (0100) + 8-bit count + 4-bit terminator = 2 bytes.
	var spec *versionSpec
	for i := range specsM {
		if len(payload)+2 <= specsM[i].dataBytes {
			spec = &specsM[i]
			break
		}
	}
	if spec == nil {
		return nil, fmt.Errorf("payload too long for QR versions 1..6 (%d bytes)", len(payload))
	}

	// Build bit stream: mode 0100 (4b), count (8b), payload bytes, terminator, byte-align, pad bytes 0xEC/0x11.
	bits := make([]byte, 0, spec.dataBytes*8)
	appendBits := func(val uint32, n int) {
		for i := n - 1; i >= 0; i-- {
			bits = append(bits, byte((val>>i)&1))
		}
	}
	appendBits(0b0100, 4)
	appendBits(uint32(len(payload)), 8)
	for _, b := range payload {
		appendBits(uint32(b), 8)
	}
	capBits := spec.dataBytes * 8
	for i := 0; i < 4 && len(bits) < capBits; i++ {
		bits = append(bits, 0)
	}
	for len(bits)%8 != 0 {
		bits = append(bits, 0)
	}
	dataCW := make([]byte, 0, spec.dataBytes)
	for i := 0; i < len(bits); i += 8 {
		var v byte
		for j := 0; j < 8; j++ {
			v = (v << 1) | bits[i+j]
		}
		dataCW = append(dataCW, v)
	}
	padToggle := false
	for len(dataCW) < spec.dataBytes {
		if !padToggle {
			dataCW = append(dataCW, 0xEC)
		} else {
			dataCW = append(dataCW, 0x11)
		}
		padToggle = !padToggle
	}

	// Split into equal blocks (for v1..v6 ECC-M, dataBytes is evenly divisible by numBlocks).
	blkSize := spec.dataBytes / spec.numBlocks
	dataBlocks := make([][]byte, spec.numBlocks)
	eccBlocks := make([][]byte, spec.numBlocks)
	gen := rsGenerator(spec.eccPerBlk)
	for b := 0; b < spec.numBlocks; b++ {
		blk := dataCW[b*blkSize : (b+1)*blkSize]
		dataBlocks[b] = blk
		eccBlocks[b] = rsRemainder(blk, gen)
	}

	// Interleave data codewords, then ECC codewords.
	interleaved := make([]byte, 0, spec.dataBytes+spec.numBlocks*spec.eccPerBlk)
	for i := 0; i < blkSize; i++ {
		for b := 0; b < spec.numBlocks; b++ {
			interleaved = append(interleaved, dataBlocks[b][i])
		}
	}
	for i := 0; i < spec.eccPerBlk; i++ {
		for b := 0; b < spec.numBlocks; b++ {
			interleaved = append(interleaved, eccBlocks[b][i])
		}
	}

	// Place function patterns & reserved format areas.
	n := spec.size
	isFunc := makeBoolGrid(n)
	base := makeBoolGrid(n)
	drawFunctionPatterns(base, isFunc, spec)
	drawCodewords(base, isFunc, interleaved)

	// Evaluate all 8 mask patterns and pick the lowest ISO penalty score.
	bestMask := 0
	bestScore := int(^uint(0) >> 1)
	var bestGrid [][]bool
	for mask := 0; mask < 8; mask++ {
		cand := cloneBoolGrid(base)
		applyMask(cand, isFunc, mask)
		drawFormatBits(cand, mask)
		sc := penaltyScore(cand)
		if sc < bestScore {
			bestScore = sc
			bestMask = mask
			bestGrid = cand
		}
	}
	_ = bestMask

	return &Matrix{
		Version: spec.version,
		Size:    n,
		Modules: bestGrid,
	}, nil
}

// EncodePNG validates text and renders a crisp sizePx x sizePx PNG with a 4-module quiet zone.
func EncodePNG(text string, sizePx int) ([]byte, error) {
	if sizePx < 64 || sizePx > 1024 {
		sizePx = 256
	}
	m, err := Encode(text)
	if err != nil {
		return nil, err
	}
	const quiet = 4
	totalModules := m.Size + 2*quiet
	img := image.NewGray(image.Rect(0, 0, sizePx, sizePx))
	white := color.Gray{Y: 255}
	black := color.Gray{Y: 0}
	for y := 0; y < sizePx; y++ {
		my := (y * totalModules) / sizePx
		for x := 0; x < sizePx; x++ {
			mx := (x * totalModules) / sizePx
			r := my - quiet
			c := mx - quiet
			if r >= 0 && r < m.Size && c >= 0 && c < m.Size && m.Modules[r][c] {
				img.SetGray(x, y, black)
			} else {
				img.SetGray(x, y, white)
			}
		}
	}
	var buf bytes.Buffer
	if err := png.Encode(&buf, img); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

// --- GF(256) Reed-Solomon arithmetic (primitive polynomial 0x11d) ---

func gfMul(x, y byte) byte {
	var z byte
	for i := 7; i >= 0; i-- {
		z = (z << 1) ^ ((z >> 7) * 0x1D)
		z ^= ((y >> i) & 1) * x
	}
	return z
}

func rsGenerator(degree int) []byte {
	res := make([]byte, degree)
	res[degree-1] = 1
	var root byte = 1
	for i := 0; i < degree; i++ {
		for j := 0; j < degree; j++ {
			res[j] = gfMul(res[j], root)
			if j+1 < degree {
				res[j] ^= res[j+1]
			}
		}
		root = gfMul(root, 0x02)
	}
	return res
}

func rsRemainder(data, gen []byte) []byte {
	rem := make([]byte, len(gen))
	for _, b := range data {
		factor := b ^ rem[0]
		copy(rem, rem[1:])
		rem[len(rem)-1] = 0
		for i, g := range gen {
			rem[i] ^= gfMul(g, factor)
		}
	}
	return rem
}

// --- Matrix construction & masking ---

func makeBoolGrid(n int) [][]bool {
	g := make([][]bool, n)
	for i := range g {
		g[i] = make([]bool, n)
	}
	return g
}

func cloneBoolGrid(src [][]bool) [][]bool {
	n := len(src)
	dst := make([][]bool, n)
	for i := range src {
		dst[i] = make([]bool, n)
		copy(dst[i], src[i])
	}
	return dst
}

func setFunc(grid, isFunc [][]bool, r, c int, dark bool) {
	n := len(grid)
	if r < 0 || r >= n || c < 0 || c >= n {
		return
	}
	grid[r][c] = dark
	isFunc[r][c] = true
}

func drawFinder(grid, isFunc [][]bool, cr, cc int) {
	for dr := -4; dr <= 4; dr++ {
		for dc := -4; dc <= 4; dc++ {
			dist := maxInt(absInt(dr), absInt(dc))
			dark := dist != 2 && dist != 4
			setFunc(grid, isFunc, cr+dr, cc+dc, dark)
		}
	}
}

func drawAlignment(grid, isFunc [][]bool, cr, cc int) {
	for dr := -2; dr <= 2; dr++ {
		for dc := -2; dc <= 2; dc++ {
			dist := maxInt(absInt(dr), absInt(dc))
			setFunc(grid, isFunc, cr+dr, cc+dc, dist != 1)
		}
	}
}

func drawFunctionPatterns(grid, isFunc [][]bool, spec *versionSpec) {
	n := spec.size
	// Timing patterns
	for i := 0; i < n; i++ {
		setFunc(grid, isFunc, 6, i, i%2 == 0)
		setFunc(grid, isFunc, i, 6, i%2 == 0)
	}
	// Three finder patterns + separators
	drawFinder(grid, isFunc, 3, 3)
	drawFinder(grid, isFunc, 3, n-4)
	drawFinder(grid, isFunc, n-4, 3)

	// Alignment patterns (v2..v6)
	coords := spec.alignCoord
	for i, r := range coords {
		for j, c := range coords {
			if (i == 0 && j == 0) || (i == 0 && j == len(coords)-1) || (i == len(coords)-1 && j == 0) {
				continue
			}
			drawAlignment(grid, isFunc, r, c)
		}
	}

	// Reserve format info strips (written after masking) + dark module
	for i := 0; i <= 5; i++ {
		setFunc(grid, isFunc, 8, i, false)
		setFunc(grid, isFunc, i, 8, false)
	}
	setFunc(grid, isFunc, 8, 7, false)
	setFunc(grid, isFunc, 8, 8, false)
	setFunc(grid, isFunc, 7, 8, false)
	for i := 0; i < 8; i++ {
		setFunc(grid, isFunc, 8, n-1-i, false)
	}
	for i := 0; i < 7; i++ {
		setFunc(grid, isFunc, n-1-i, 8, false)
	}
	setFunc(grid, isFunc, n-8, 8, true) // dark module
}

func drawCodewords(grid, isFunc [][]bool, data []byte) {
	n := len(grid)
	bitIdx := 0
	totalBits := len(data) * 8
	for right := n - 1; right >= 1; right -= 2 {
		if right == 6 {
			right = 5 // skip vertical timing column
		}
		for vert := 0; vert < n; vert++ {
			for j := 0; j < 2; j++ {
				col := right - j
				upward := ((right + 1) & 2) == 0
				row := vert
				if upward {
					row = n - 1 - vert
				}
				if !isFunc[row][col] && bitIdx < totalBits {
					dark := ((data[bitIdx>>3] >> (7 - (bitIdx & 7))) & 1) != 0
					grid[row][col] = dark
					bitIdx++
				}
			}
		}
	}
}

func applyMask(grid, isFunc [][]bool, mask int) {
	n := len(grid)
	for r := 0; r < n; r++ {
		for c := 0; c < n; c++ {
			if isFunc[r][c] {
				continue
			}
			var invert bool
			switch mask {
			case 0:
				invert = (r+c)%2 == 0
			case 1:
				invert = r%2 == 0
			case 2:
				invert = c%3 == 0
			case 3:
				invert = (r+c)%3 == 0
			case 4:
				invert = (r/2+c/3)%2 == 0
			case 5:
				invert = (r*c)%2+(r*c)%3 == 0
			case 6:
				invert = ((r*c)%2+(r*c)%3)%2 == 0
			case 7:
				invert = ((r+c)%2+(r*c)%3)%2 == 0
			}
			if invert {
				grid[r][c] = !grid[r][c]
			}
		}
	}
}

func drawFormatBits(grid [][]bool, mask int) {
	// ECC Level M format indicator = 00 (0), combined with 3-bit mask.
	data := (0 << 3) | mask
	rem := data
	for i := 0; i < 10; i++ {
		rem = (rem << 1) ^ ((rem >> 9) * 0x537)
	}
	bits := ((data << 10) | rem) ^ 0x5412

	n := len(grid)
	for i := 0; i <= 5; i++ {
		grid[i][8] = ((bits >> i) & 1) != 0
	}
	grid[7][8] = ((bits >> 6) & 1) != 0
	grid[8][8] = ((bits >> 7) & 1) != 0
	grid[8][7] = ((bits >> 8) & 1) != 0
	for i := 9; i < 15; i++ {
		grid[8][14-i] = ((bits >> i) & 1) != 0
	}
	for i := 0; i < 8; i++ {
		grid[8][n-1-i] = ((bits >> i) & 1) != 0
	}
	for i := 8; i < 15; i++ {
		grid[n-15+i][8] = ((bits >> i) & 1) != 0
	}
	grid[n-8][8] = true
}

func penaltyScore(grid [][]bool) int {
	n := len(grid)
	score := 0
	// Rule 1: adjacent same-color modules in rows & cols
	for r := 0; r < n; r++ {
		runColor := grid[r][0]
		runLen := 1
		for c := 1; c < n; c++ {
			if grid[r][c] == runColor {
				runLen++
				if runLen == 5 {
					score += 3
				} else if runLen > 5 {
					score++
				}
			} else {
				runColor = grid[r][c]
				runLen = 1
			}
		}
	}
	for c := 0; c < n; c++ {
		runColor := grid[0][c]
		runLen := 1
		for r := 1; r < n; r++ {
			if grid[r][c] == runColor {
				runLen++
				if runLen == 5 {
					score += 3
				} else if runLen > 5 {
					score++
				}
			} else {
				runColor = grid[r][c]
				runLen = 1
			}
		}
	}
	// Rule 2: 2x2 same-color blocks
	for r := 0; r < n-1; r++ {
		for c := 0; c < n-1; c++ {
			v := grid[r][c]
			if v == grid[r][c+1] && v == grid[r+1][c] && v == grid[r+1][c+1] {
				score += 3
			}
		}
	}
	// Rule 4: dark/light balance
	dark := 0
	for r := 0; r < n; r++ {
		for c := 0; c < n; c++ {
			if grid[r][c] {
				dark++
			}
		}
	}
	total := n * n
	k := (absInt(dark*20-total*10) + total - 1) / total
	if k > 0 {
		score += (k - 1) * 10
	}
	return score
}

func absInt(x int) int {
	if x < 0 {
		return -x
	}
	return x
}

func maxInt(a, b int) int {
	if a > b {
		return a
	}
	return b
}
