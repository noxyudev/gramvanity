//go:build windows

package tray

import "math"

// rgbaColor represents a non-premultiplied sRGB color with 0..255 alpha.
type rgbaColor struct {
	R, G, B, A uint8
}

func rgbC(r, g, b uint8) rgbaColor {
	return rgbaColor{R: r, G: g, B: b, A: 255}
}

func rgbaC(r, g, b, a uint8) rgbaColor {
	return rgbaColor{R: r, G: g, B: b, A: a}
}

func lerpColor(a, b rgbaColor, t float64) rgbaColor {
	if t <= 0 {
		return a
	}
	if t >= 1 {
		return b
	}
	return rgbaColor{
		R: uint8(math.Round(float64(a.R) + (float64(b.R)-float64(a.R))*t)),
		G: uint8(math.Round(float64(a.G) + (float64(b.G)-float64(a.G))*t)),
		B: uint8(math.Round(float64(a.B) + (float64(b.B)-float64(a.B))*t)),
		A: uint8(math.Round(float64(a.A) + (float64(b.A)-float64(a.A))*t)),
	}
}

// dibCanvas wraps a top-down 32-bit BGRA pixel buffer returned by CreateDIBSection.
// All drawing primitives use analytical Signed Distance Fields (SDF) or supersampling
// for crisp, dependency-free anti-aliasing with zero float syscall ABI issues.
type dibCanvas struct {
	pix []byte
	w   int
	h   int
}

func newDIBCanvas(pix []byte, w, h int) *dibCanvas {
	return &dibCanvas{pix: pix, w: w, h: h}
}

func (c *dibCanvas) clear(col rgbaColor) {
	n := c.w * c.h * 4
	if n > len(c.pix) {
		n = len(c.pix)
	}
	for i := 0; i < n; i += 4 {
		c.pix[i+0] = col.B
		c.pix[i+1] = col.G
		c.pix[i+2] = col.R
		c.pix[i+3] = 255
	}
}

// blendPixel composites col scaled by cov (0..1) over an opaque destination pixel.
func (c *dibCanvas) blendPixel(x, y int, col rgbaColor, cov float64) {
	if x < 0 || y < 0 || x >= c.w || y >= c.h {
		return
	}
	a := (float64(col.A) / 255.0) * cov
	if a <= 0.001 {
		return
	}
	if a >= 0.999 {
		idx := (y*c.w + x) * 4
		c.pix[idx+0] = col.B
		c.pix[idx+1] = col.G
		c.pix[idx+2] = col.R
		c.pix[idx+3] = 255
		return
	}
	idx := (y*c.w + x) * 4
	inv := 1.0 - a
	c.pix[idx+0] = uint8(math.Round(float64(c.pix[idx+0])*inv + float64(col.B)*a))
	c.pix[idx+1] = uint8(math.Round(float64(c.pix[idx+1])*inv + float64(col.G)*a))
	c.pix[idx+2] = uint8(math.Round(float64(c.pix[idx+2])*inv + float64(col.R)*a))
	c.pix[idx+3] = 255
}

func clamp01(v float64) float64 {
	if v < 0 {
		return 0
	}
	if v > 1 {
		return 1
	}
	return v
}

// aaCov converts a signed distance (negative = inside) to pixel coverage in [0,1].
func aaCov(dist float64) float64 {
	return clamp01(0.5 - dist)
}

func sdRoundBox(px, py, cx, cy, hw, hh, r float64) float64 {
	if r < 0 {
		r = 0
	}
	maxR := math.Min(hw, hh)
	if r > maxR {
		r = maxR
	}
	qx := math.Abs(px-cx) - hw + r
	qy := math.Abs(py-cy) - hh + r
	ox := math.Max(qx, 0)
	oy := math.Max(qy, 0)
	outside := math.Hypot(ox, oy)
	inside := math.Min(math.Max(qx, qy), 0)
	return outside + inside - r
}

func sdSegment(px, py, ax, ay, bx, by float64) float64 {
	pax, pay := px-ax, py-ay
	bax, bay := bx-ax, by-ay
	denom := bax*bax + bay*bay
	h := 0.0
	if denom > 1e-12 {
		h = clamp01((pax*bax + pay*bay) / denom)
	}
	dx := pax - bax*h
	dy := pay - bay*h
	return math.Hypot(dx, dy)
}

// drawRoundBox renders an anti-aliased rounded rectangle with fill, optional inner 1px border,
// and optional subtle top rim-light (inset 0 1px 0).
func (c *dibCanvas) drawRoundBox(rc rect, radius float64, fill, border rgbaColor, borderW float64, rimAlpha uint8) {
	if rc.Right <= rc.Left || rc.Bottom <= rc.Top {
		return
	}
	x0 := int(rc.Left) - 1
	y0 := int(rc.Top) - 1
	x1 := int(rc.Right) + 1
	y1 := int(rc.Bottom) + 1

	cx := float64(rc.Left+rc.Right) * 0.5
	cy := float64(rc.Top+rc.Bottom) * 0.5
	hw := float64(rc.Right-rc.Left) * 0.5
	hh := float64(rc.Bottom-rc.Top) * 0.5
	if radius > math.Min(hw, hh) {
		radius = math.Min(hw, hh)
	}

	hasBorder := border.A > 0 && borderW > 0
	for y := y0; y <= y1; y++ {
		py := float64(y) + 0.5
		for x := x0; x <= x1; x++ {
			px := float64(x) + 0.5
			d := sdRoundBox(px, py, cx, cy, hw, hh, radius)
			outerCov := aaCov(d)
			if outerCov <= 0.001 {
				continue
			}
			if fill.A > 0 {
				c.blendPixel(x, y, fill, outerCov)
			}
			if hasBorder {
				innerCov := aaCov(d + borderW)
				ringCov := outerCov - innerCov
				if ringCov > 0.001 {
					c.blendPixel(x, y, border, ringCov)
				}
			}
			// Subtle top rim-light just inside the top horizontal edge
			if rimAlpha > 0 && py >= float64(rc.Top)+borderW && py < float64(rc.Top)+borderW+1.25 {
				// Fade smoothly along the rounded corners
				edgeX := math.Max(hw-radius, 0)
				dx := math.Abs(px - cx)
				if dx <= edgeX+radius*0.65 {
					fade := 1.0
					if dx > edgeX && radius > 0 {
						fade = clamp01(1.0 - (dx-edgeX)/(radius*0.65))
					}
					vFade := clamp01(1.0 - (py-(float64(rc.Top)+borderW))/1.25)
					c.blendPixel(x, y, rgbaColor{255, 255, 255, rimAlpha}, fade*vFade*outerCov)
				}
			}
		}
	}
}

// drawTopRimLine paints a subtle 1px horizontal top highlight inside the card edge.
func (c *dibCanvas) drawTopRimLine(x0, x1, y int, col rgbaColor) {
	if y < 0 || y >= c.h {
		return
	}
	w := x1 - x0
	if w <= 0 {
		return
	}
	fadeLen := math.Min(18.0, float64(w)*0.15)
	for x := x0; x < x1; x++ {
		f := 1.0
		if d := float64(x - x0); d < fadeLen {
			f = d / fadeLen
		} else if d := float64(x1 - 1 - x); d < fadeLen {
			f = d / fadeLen
		}
		c.blendPixel(x, y, col, f)
	}
}

// drawCircle renders an anti-aliased ref-4.png-style circle (borderless or optional soft ring)
// with an optional delicate top inner rim highlight.
func (c *dibCanvas) drawCircle(cx, cy, r float64, fill, border rgbaColor, borderW float64, rimAlpha uint8) {
	x0 := int(math.Floor(cx - r - 2))
	y0 := int(math.Floor(cy - r - 2))
	x1 := int(math.Ceil(cx + r + 2))
	y1 := int(math.Ceil(cy + r + 2))

	hasBorder := border.A > 0 && borderW > 0
	for y := y0; y <= y1; y++ {
		py := float64(y) + 0.5
		for x := x0; x <= x1; x++ {
			px := float64(x) + 0.5
			dx := px - cx
			dy := py - cy
			d := math.Hypot(dx, dy) - r
			cov := aaCov(d)
			if cov <= 0.001 {
				continue
			}
			c.blendPixel(x, y, fill, cov)
			// Delicate upper-hemisphere inner specular arc for OLED depth without a harsh outline.
			if rimAlpha > 0 && d < -0.2 && d > -1.7 && dy < 0 {
				ny := -dy / r
				band := clamp01(1.0 - math.Abs(d+0.85)/0.85)
				arcF := clamp01((ny - 0.15) / 0.85)
				c.blendPixel(x, y, rgbaColor{255, 255, 255, rimAlpha}, cov*band*arcF)
			}
			if hasBorder {
				inner := aaCov(d + borderW)
				ring := cov - inner
				if ring > 0.001 {
					c.blendPixel(x, y, border, ring)
				}
			}
		}
	}
}

// drawCircleFocusRing draws a crisp anti-aliased focus ring outside a circular button.
func (c *dibCanvas) drawCircleFocusRing(cx, cy, r float64, col rgbaColor, strokeW float64) {
	outer := r + strokeW*0.5
	inner := r - strokeW*0.5
	x0 := int(math.Floor(cx - outer - 2))
	y0 := int(math.Floor(cy - outer - 2))
	x1 := int(math.Ceil(cx + outer + 2))
	y1 := int(math.Ceil(cy + outer + 2))
	for y := y0; y <= y1; y++ {
		py := float64(y) + 0.5
		for x := x0; x <= x1; x++ {
			px := float64(x) + 0.5
			d := math.Hypot(px-cx, py-cy)
			cov := aaCov(d-outer) - aaCov(d-inner)
			if cov > 0.001 {
				c.blendPixel(x, y, col, cov)
			}
		}
	}
}

type pt2 struct{ x, y float64 }

func cubicBezier(p0, p1, p2, p3 pt2, t float64) pt2 {
	mt := 1 - t
	return pt2{
		x: mt*mt*mt*p0.x + 3*mt*mt*t*p1.x + 3*mt*t*t*p2.x + t*t*t*p3.x,
		y: mt*mt*mt*p0.y + 3*mt*mt*t*p1.y + 3*mt*t*t*p2.y + t*t*t*p3.y,
	}
}

func pointInPoly(px, py float64, poly []pt2) bool {
	inside := false
	j := len(poly) - 1
	for i := 0; i < len(poly); i++ {
		xi, yi := poly[i].x, poly[i].y
		xj, yj := poly[j].x, poly[j].y
		if (yi > py) != (yj > py) && px < (xj-xi)*(py-yi)/(yj-yi)+xi {
			inside = !inside
		}
		j = i
	}
	return inside
}

// fillPolySS rasterizes a polygon using 4x4 stratified supersampling.
func (c *dibCanvas) fillPolySS(poly []pt2, col rgbaColor) {
	if len(poly) < 3 {
		return
	}
	minX, minY := poly[0].x, poly[0].y
	maxX, maxY := minX, minY
	for _, p := range poly[1:] {
		if p.x < minX {
			minX = p.x
		}
		if p.x > maxX {
			maxX = p.x
		}
		if p.y < minY {
			minY = p.y
		}
		if p.y > maxY {
			maxY = p.y
		}
	}
	x0, y0 := int(math.Floor(minX)), int(math.Floor(minY))
	x1, y1 := int(math.Ceil(maxX)), int(math.Ceil(maxY))
	const ss = 4
	inv := 1.0 / float64(ss)
	invTotal := 1.0 / float64(ss*ss)

	for y := y0; y <= y1; y++ {
		for x := x0; x <= x1; x++ {
			hits := 0
			for sy := 0; sy < ss; sy++ {
				py := float64(y) + (float64(sy)+0.5)*inv
				for sx := 0; sx < ss; sx++ {
					px := float64(x) + (float64(sx)+0.5)*inv
					if pointInPoly(px, py, poly) {
						hits++
					}
				}
			}
			if hits > 0 {
				c.blendPixel(x, y, col, float64(hits)*invTotal)
			}
		}
	}
}

// drawBrandMark draws the 20x16 gramvanity address-tail mark from ui/web/index.html:
//
//	viewBox="0 0 20 16"
//	dots: (2, 8, r=2) and (9, 8, r=2) in leftCol
//	bar:  (14, 0, w=6, h=16, rx=1.5) in rightCol
func (c *dibCanvas) drawBrandMark(x, y, w, h float64, leftCol, rightCol rgbaColor) {
	// Maps the 20x16 header mark (••▮) into (x, y, w, h) with analytical SDF anti-aliasing.
	sx := w / 20.0
	sy := h / 16.0
	sMin := math.Min(sx, sy)
	x0 := int(math.Floor(x - 1))
	y0 := int(math.Floor(y - 1))
	x1 := int(math.Ceil(x + w + 1))
	y1 := int(math.Ceil(y + h + 1))

	d1cx, d1cy := x+2.0*sx, y+8.0*sy
	d2cx, d2cy := x+9.0*sx, y+8.0*sy
	dotR := 2.0 * sMin

	bcx, bcy := x+17.0*sx, y+8.0*sy
	bhw, bhh := 3.0*sx, 8.0*sy
	br := 1.5 * sMin

	for py := y0; py <= y1; py++ {
		fpy := float64(py) + 0.5
		for px := x0; px <= x1; px++ {
			fpx := float64(px) + 0.5
			dDot1 := math.Hypot(fpx-d1cx, fpy-d1cy) - dotR
			dDot2 := math.Hypot(fpx-d2cx, fpy-d2cy) - dotR
			covDot := aaCov(math.Min(dDot1, dDot2))
			if covDot > 0.001 {
				c.blendPixel(px, py, leftCol, covDot)
			}
			covBar := aaCov(sdRoundBox(fpx, fpy, bcx, bcy, bhw, bhh, br))
			if covBar > 0.001 {
				c.blendPixel(px, py, rightCol, covBar)
			}
		}
	}
}

// strokeSDF evaluates a distance function inside box (x,y,size,size) mapped to viewBox [0,24]x[0,24]
// and renders it with perfect analytical anti-aliasing.
func (c *dibCanvas) strokeSDF(x, y, size, strokeUnits float64, col rgbaColor, distFn func(vx, vy float64) float64) {
	scale := size / 24.0
	halfW := strokeUnits * 0.5
	x0 := int(math.Floor(x - 2))
	y0 := int(math.Floor(y - 2))
	x1 := int(math.Ceil(x + size + 2))
	y1 := int(math.Ceil(y + size + 2))
	for pyI := y0; pyI <= y1; pyI++ {
		vy := (float64(pyI) + 0.5 - y) / scale
		for pxI := x0; pxI <= x1; pxI++ {
			vx := (float64(pxI) + 0.5 - x) / scale
			dPx := (distFn(vx, vy) - halfW) * scale
			cov := aaCov(dPx)
			if cov > 0.001 {
				c.blendPixel(pxI, pyI, col, cov)
			}
		}
	}
}

// drawIconOpen renders a crisp rounded external-open icon centered inside (x, y, size, size).
func (c *dibCanvas) drawIconOpen(cx, cy, size float64, col rgbaColor) {
	x := cx - size*0.5
	y := cy - size*0.5
	c.strokeSDF(x, y, size, 2.15, col, func(vx, vy float64) float64 {
		// Clean open rounded frame on bottom-left
		dFrame := math.Min(
			sdSegment(vx, vy, 11.0, 5.5, 6.9, 5.5),
			sdSegment(vx, vy, 4.5, 7.9, 4.5, 17.1),
		)
		dFrame = math.Min(dFrame, sdSegment(vx, vy, 6.9, 19.5, 15.1, 19.5))
		dFrame = math.Min(dFrame, sdSegment(vx, vy, 17.5, 17.1, 17.5, 13.0))
		// Quarter-circle corner arcs for crisp continuity
		dFrame = math.Min(dFrame, sdArc(vx, vy, 6.9, 7.9, 2.4, math.Pi, 1.5*math.Pi))
		dFrame = math.Min(dFrame, sdArc(vx, vy, 6.9, 17.1, 2.4, 0.5*math.Pi, math.Pi))
		dFrame = math.Min(dFrame, sdArc(vx, vy, 15.1, 17.1, 2.4, 0, 0.5*math.Pi))
		// Arrow pointing top-right
		dArrow := math.Min(
			sdSegment(vx, vy, 10.6, 13.4, 19.0, 5.0),
			sdSegment(vx, vy, 13.8, 5.0, 19.0, 5.0),
		)
		dArrow = math.Min(dArrow, sdSegment(vx, vy, 19.0, 5.0, 19.0, 10.2))
		return math.Min(dFrame, dArrow)
	})
}

// sdArc returns distance from (px,py) to a circular arc centered at (cx,cy) with radius r
// spanning [a0, a1] radians (0 = +X, PI/2 = +Y clockwise in screen space), round caps.
func sdArc(px, py, cx, cy, r, a0, a1 float64) float64 {
	dx, dy := px-cx, py-cy
	ang := math.Atan2(dy, dx)
	// Normalize ang into [a0, a0 + 2*pi)
	for ang < a0 {
		ang += 2 * math.Pi
	}
	for ang >= a0+2*math.Pi {
		ang -= 2 * math.Pi
	}
	if ang <= a1 {
		return math.Abs(math.Hypot(dx, dy) - r)
	}
	x0, y0 := cx+r*math.Cos(a0), cy+r*math.Sin(a0)
	x1, y1 := cx+r*math.Cos(a1), cy+r*math.Sin(a1)
	return math.Min(math.Hypot(px-x0, py-y0), math.Hypot(px-x1, py-y1))
}

// drawIconStop renders a bold rounded stop square matching ref-4.png icon weight.
func (c *dibCanvas) drawIconStop(cx, cy, size float64, col rgbaColor) {
	half := size * 0.255
	rad := size * 0.085
	x0 := int(math.Floor(cx - half - 2))
	y0 := int(math.Floor(cy - half - 2))
	x1 := int(math.Ceil(cx + half + 2))
	y1 := int(math.Ceil(cy + half + 2))
	for y := y0; y <= y1; y++ {
		py := float64(y) + 0.5
		for x := x0; x <= x1; x++ {
			px := float64(x) + 0.5
			cov := aaCov(sdRoundBox(px, py, cx, cy, half, half, rad))
			if cov > 0.001 {
				c.blendPixel(x, y, col, cov)
			}
		}
	}
}

// drawIconQuit renders the symmetric power icon (#ic-power) with round caps.
func (c *dibCanvas) drawIconQuit(cx, cy, size float64, col rgbaColor) {
	x := cx - size*0.5
	y := cy - size*0.5
	c.strokeSDF(x, y, size, 2.25, col, func(vx, vy float64) float64 {
		// Opening symmetrically at the top (-90° = 3*pi/2); arc goes from -42° around bottom to 222°
		a0 := -42.0 * math.Pi / 180.0
		a1 := 222.0 * math.Pi / 180.0
		dArc := sdArc(vx, vy, 12.0, 12.8, 7.2, a0, a1)
		dStem := sdSegment(vx, vy, 12.0, 3.8, 12.0, 11.4)
		return math.Min(dArc, dStem)
	})
}

// drawIconCopy renders the crisp #ic-copy overlapping rectangles icon.
func (c *dibCanvas) drawIconCopy(cx, cy, size float64, col rgbaColor) {
	x := cx - size*0.5
	y := cy - size*0.5
	c.strokeSDF(x, y, size, 1.9, col, func(vx, vy float64) float64 {
		// Front rounded square: (9,9) to (20.5,20.5) => center (14.75, 14.75), half 5.75
		dFront := math.Abs(sdRoundBox(vx, vy, 14.75, 14.75, 5.75, 5.75, 2.2))
		// Back L-shaped sheet outline with clean gap before the front sheet
		dBack := sdSegment(vx, vy, 5.7, 3.5, 12.3, 3.5)
		dBack = math.Min(dBack, sdSegment(vx, vy, 3.5, 5.7, 3.5, 12.3))
		dBack = math.Min(dBack, sdSegment(vx, vy, 14.5, 5.7, 14.5, 6.3))
		dBack = math.Min(dBack, sdSegment(vx, vy, 5.7, 14.5, 6.3, 14.5))
		dBack = math.Min(dBack, sdArc(vx, vy, 5.7, 5.7, 2.2, math.Pi, 1.5*math.Pi))
		dBack = math.Min(dBack, sdArc(vx, vy, 12.3, 5.7, 2.2, 1.5*math.Pi, 2.0*math.Pi))
		dBack = math.Min(dBack, sdArc(vx, vy, 5.7, 12.3, 2.2, 0.5*math.Pi, math.Pi))
		return math.Min(dFront, dBack)
	})
}

// drawIconCheck renders the crisp #ic-check checkmark with round caps.
func (c *dibCanvas) drawIconCheck(cx, cy, size float64, col rgbaColor) {
	x := cx - size*0.5
	y := cy - size*0.5
	c.strokeSDF(x, y, size, 2.4, col, func(vx, vy float64) float64 {
		return math.Min(
			sdSegment(vx, vy, 4.8, 12.5, 9.6, 17.3),
			sdSegment(vx, vy, 9.6, 17.3, 19.2, 7.2),
		)
	})
}

// drawIconChevron renders a centered symmetric left or right chevron.
func (c *dibCanvas) drawIconChevron(cx, cy, size float64, col rgbaColor, right bool) {
	x := cx - size*0.5
	y := cy - size*0.5
	c.strokeSDF(x, y, size, 2.2, col, func(vx, vy float64) float64 {
		if right {
			return math.Min(
				sdSegment(vx, vy, 9.5, 6.2, 15.2, 12.0),
				sdSegment(vx, vy, 15.2, 12.0, 9.5, 17.8),
			)
		}
		return math.Min(
			sdSegment(vx, vy, 14.5, 6.2, 8.8, 12.0),
			sdSegment(vx, vy, 8.8, 12.0, 14.5, 17.8),
		)
	})
}
