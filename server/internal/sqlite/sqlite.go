// Package sqlite opens the server's databases.
package sqlite

import (
	"context"
	"database/sql"

	_ "modernc.org/sqlite"
)

type DB struct {
	*sql.DB
}

// Open opens the database at path, or an in-memory one for an empty path.
func Open(path string) (DB, error) {
	if path == "" {
		path = ":memory:"
	}
	db, err := sql.Open("sqlite", path+"?_pragma=busy_timeout(5000)&_pragma=journal_mode(WAL)&_pragma=synchronous(NORMAL)")
	if err != nil {
		return DB{}, err
	}
	// A second connection to an in-memory database would open another one.
	db.SetMaxOpenConns(1)
	return DB{db}, nil
}

// Transact commits what f does, or nothing when it fails.
func (db DB) Transact(f func(*sql.Tx) error) error {
	tx, err := db.BeginTx(context.Background(), nil)
	if err != nil {
		return err
	}
	if err := f(tx); err != nil {
		tx.Rollback()
		return err
	}
	return tx.Commit()
}
