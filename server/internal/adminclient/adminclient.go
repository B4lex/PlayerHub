package adminclient

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"net/http"
	"net/http/cookiejar"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"time"
)

var ErrDisplayNameTaken = errors.New("display name taken")

// PasswordVariable names the environment variable that holds the admin password, so it does
// not show in the process list as a flag would.
const PasswordVariable = "PLAYERHUB_ADMIN_PASSWORD"

// NewClient returns a client for the admin API at admin, logged in with the password in
// PasswordVariable when it is set. Each request's context bounds how long it may take.
func NewClient(ctx context.Context, admin string) (*http.Client, error) {
	jar, err := cookiejar.New(nil)
	if err != nil {
		return nil, err
	}
	client := &http.Client{Jar: jar}
	password := os.Getenv(PasswordVariable)
	if password == "" {
		return client, nil
	}
	body, err := json.Marshal(struct {
		Password string `json:"password"`
	}{password})
	if err != nil {
		return nil, err
	}
	request, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint(admin, "/api/login"), bytes.NewReader(body))
	if err != nil {
		return nil, err
	}
	request.Header.Set("Content-Type", "application/json")
	response, err := client.Do(request)
	if err != nil {
		return nil, err
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusNoContent {
		return nil, fmt.Errorf("cannot log in to %s: %w", admin, failure(response))
	}
	return client, nil
}

func failure(response *http.Response) error {
	var reply struct {
		Detail string `json:"detail"`
	}
	json.NewDecoder(response.Body).Decode(&reply)
	err := errors.New(response.Status)
	if reply.Detail != "" {
		err = fmt.Errorf("%s: %s", response.Status, reply.Detail)
	}
	if response.StatusCode == http.StatusUnauthorized && response.Request.URL.Path != "/api/login" {
		err = fmt.Errorf("%w; set %s to the admin password", err, PasswordVariable)
	}
	return err
}

func IssueSession(ctx context.Context, client *http.Client, admin, displayName string, token []byte) ([]byte, error) {
	body, err := json.Marshal(struct {
		DisplayName string `json:"displayName"`
		Token       []byte `json:"token,omitempty"`
	}{displayName, token})
	if err != nil {
		return nil, err
	}
	request, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint(admin, "/api/sessions"), bytes.NewReader(body))
	if err != nil {
		return nil, err
	}
	request.Header.Set("Content-Type", "application/json")
	response, err := client.Do(request)
	if err != nil {
		return nil, err
	}
	defer response.Body.Close()
	switch response.StatusCode {
	case http.StatusConflict:
		return nil, ErrDisplayNameTaken
	case http.StatusOK, http.StatusCreated:
	default:
		return nil, failure(response)
	}
	var reply struct {
		Token []byte `json:"token"`
	}
	if err := json.NewDecoder(response.Body).Decode(&reply); err != nil {
		return nil, err
	}
	if len(reply.Token) == 0 {
		return nil, errors.New("the reply has no token")
	}
	return reply.Token, nil
}

type FormRef struct {
	Plugin string `json:"plugin"`
	FormID uint32 `json:"formId"`
}

type Player struct {
	ID           string   `json:"id"`
	Name         string   `json:"name"`
	Virtual      bool     `json:"virtual"`
	InWorld      bool     `json:"inWorld"`
	InteriorCell *FormRef `json:"interiorCell"`
	Worldspace   *FormRef `json:"worldspace"`
	Position     *struct {
		X float64 `json:"x"`
		Y float64 `json:"y"`
		Z float64 `json:"z"`
	} `json:"position"`
}

func Players(ctx context.Context, client *http.Client, admin string) ([]Player, error) {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint(admin, "/api/state"), nil)
	if err != nil {
		return nil, err
	}
	response, err := client.Do(request)
	if err != nil {
		return nil, err
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		return nil, failure(response)
	}
	var state struct {
		Players []Player `json:"players"`
	}
	if err := json.NewDecoder(response.Body).Decode(&state); err != nil {
		return nil, err
	}
	return state.Players, nil
}

func endpoint(admin, path string) string {
	return strings.TrimSuffix(admin, "/") + path
}

type SessionFile struct {
	Run    string            `json:"run,omitempty"`
	Tokens map[string][]byte `json:"tokens"`
}

func DefaultSessionsPath(tool, serverURL string) (string, error) {
	u, err := url.Parse(serverURL)
	if err != nil {
		return "", err
	}
	cache, err := os.UserCacheDir()
	if err != nil {
		return "", err
	}
	host := strings.Map(func(r rune) rune {
		if 'a' <= r && r <= 'z' || 'A' <= r && r <= 'Z' || '0' <= r && r <= '9' || r == '.' || r == '-' {
			return r
		}
		return '_'
	}, u.Host)
	return filepath.Join(cache, "playerhub", tool+"-"+host+".json"), nil
}

func LoadSessions(path string) (SessionFile, error) {
	file := SessionFile{Tokens: make(map[string][]byte)}
	data, err := os.ReadFile(path)
	if errors.Is(err, fs.ErrNotExist) {
		return file, nil
	}
	if err != nil {
		return file, err
	}
	if err := json.Unmarshal(data, &file); err != nil {
		return file, fmt.Errorf("%s: %w", path, err)
	}
	if file.Tokens == nil {
		file.Tokens = make(map[string][]byte)
	}
	return file, nil
}

// IssueSessions returns a session token for each name, resuming those file holds, and saves the
// file at path when it has changed. remedy tells what to do about a name another session took.
func IssueSessions(ctx context.Context, client *http.Client, admin, path string, file SessionFile, names []string,
	remedy string) ([][]byte, error) {
	tokens := make([][]byte, len(names))
	changed := false
	var issueErr error
	for i, name := range names {
		issueCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
		token, err := IssueSession(issueCtx, client, admin, name, file.Tokens[name])
		cancel()
		if errors.Is(err, ErrDisplayNameTaken) {
			issueErr = fmt.Errorf("%s is taken by a session %s does not hold; %s", name, path, remedy)
			break
		}
		if err != nil {
			issueErr = fmt.Errorf("cannot get a session for %s from %s: %w", name, admin, err)
			break
		}
		changed = changed || !bytes.Equal(token, file.Tokens[name])
		file.Tokens[name], tokens[i] = token, token
	}
	// Sessions issued before a failure are kept too, or their names would stay taken.
	if changed {
		if err := SaveSessions(path, file); err != nil {
			return nil, errors.Join(issueErr, err)
		}
	}
	if issueErr != nil {
		return nil, issueErr
	}
	return tokens, nil
}

func SaveSessions(path string, file SessionFile) error {
	data, err := json.MarshalIndent(file, "", "\t")
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		return err
	}
	temporary := path + ".tmp"
	if err := os.WriteFile(temporary, data, 0o600); err != nil {
		return err
	}
	return os.Rename(temporary, path)
}
