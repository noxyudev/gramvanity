// Package web embeds the offline Control Center static assets (HTML, CSS, JS, i18n).
package web

import (
	"embed"
	"io/fs"
)

//go:embed index.html app.css theme.js app.js favicon.svg icon-192.png i18n/*.json fonts/*.ttf
var rawFS embed.FS

// FS returns the embedded static web asset filesystem.
func FS() fs.FS {
	return rawFS
}
