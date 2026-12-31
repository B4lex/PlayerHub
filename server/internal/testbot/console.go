package testbot

import (
	"bufio"
	"fmt"
	"os"
	"time"
)

func Say(format string, args ...any) {
	fmt.Printf(time.Now().Format("15:04:05 ")+format+"\n", args...)
}

// Lines returns the lines typed into the console.
func Lines() <-chan string {
	lines := make(chan string)
	go func() {
		scanner := bufio.NewScanner(os.Stdin)
		for scanner.Scan() {
			lines <- scanner.Text()
		}
	}()
	return lines
}

func ArgAt(args []string, i int) string {
	if i < len(args) {
		return args[i]
	}
	return ""
}

// ParseSwitch reads on or off from the last argument, which must be at i.
func ParseSwitch(args []string, i int) (on, ok bool) {
	if len(args) != i+1 {
		return false, false
	}
	return args[i] == "on", args[i] == "on" || args[i] == "off"
}

func OnOff(on bool) string {
	if on {
		return "on"
	}
	return "off"
}
