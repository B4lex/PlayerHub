// Package httpjson writes the admin API's replies.
package httpjson

import (
	"encoding/json"
	"net/http"
)

func Reply(w http.ResponseWriter, status int, body any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(body)
}

func Fail(w http.ResponseWriter, status int, detail string) {
	Reply(w, status, map[string]string{"detail": detail})
}
