#!/bin/bash
# Acceptance: both browsers a desktop is judged by do their work with no display at all (headless).
#
#   linux/check/browsers-check.sh          # in the desktop's terminal or over SSH: it needs no display
#
# a) chrome --headless renders a page (--dump-dom of a data: URL says hi)
# b) firefox --headless writes a screenshot of https://example.com
#
# It writes nothing outside $HOME/.xdesk-check-browsers, which it makes fresh on every run. Exit 0 PASS, non-zero FAIL.
set -u

dir=$HOME/.xdesk-check-browsers
failures=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }

rm -rf "$dir"; mkdir -p "$dir"
if timeout 60 /opt/google/chrome/chrome --headless=new --no-sandbox --user-data-dir="$dir/chrome" \
        --dump-dom "data:text/html,<p>hi</p>" 2>/dev/null | head -c 80 | grep -q hi; then
    pass "a) chrome --headless rendered a data: page"
else
    fail "a) chrome --headless did not render a data: page"
fi
if timeout 90 firefox --headless --screenshot "$dir/firefox.png" https://example.com >/dev/null 2>&1 \
        && [ -s "$dir/firefox.png" ]; then
    pass "b) firefox --headless wrote a screenshot ($(wc -c < "$dir/firefox.png") bytes)"
else
    fail "b) firefox --headless did not write a screenshot of https://example.com"
fi

echo
if [ "$failures" -eq 0 ]; then
    echo "PASS — both browsers run with no display."
    exit 0
fi
echo "$failures FAIL"
exit 1
