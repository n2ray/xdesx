#!/bin/bash
# Acceptance: both browsers a desktop is judged by do their work with no display at all (headless).
#
#   linux/check/browsers-check.sh          # in the desktop's terminal or over SSH: it needs no display
#
# a) chrome --headless renders a page (--dump-dom of a data: URL contains the paragraph it was given)
# b) firefox --headless writes a screenshot of a local page (PNG, not a blank 1-pixel file)
#
# Both pages are local: the check asks whether the browser renders, and a browser that fails because the phone has no
# network has not answered that question.
#
# It writes nothing outside $HOME/.xdesk-check-browsers, which it makes fresh on every run. Exit 0 PASS, non-zero FAIL.
set -u

dir=$HOME/.xdesk-check-browsers
failures=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; }

rm -rf "$dir"; mkdir -p "$dir"
cat >"$dir/page.html" <<'HTML'
<!doctype html><meta charset=utf-8><title>xdesk check</title>
<body style="margin:0;background:#123456"><h1 style="color:#fff;font:48px sans-serif">xdesk renders this page</h1>
HTML

chrome=/opt/google/chrome/chrome
[ -x "$chrome" ] || chrome=$(command -v google-chrome-stable || command -v google-chrome || true)
if [ -z "$chrome" ] || [ ! -x "$chrome" ]; then
    fail "a) no Chrome: /opt/google/chrome/chrome and google-chrome-stable are both missing (xdesk-core installs the wrapper)"
else
    if timeout 60 "$chrome" --headless=new --no-sandbox --user-data-dir="$dir/chrome" \
            --dump-dom "data:text/html,<p>hi</p>" 2>/dev/null | grep -q '<p>hi</p>'; then
        pass "a) chrome --headless rendered a data: page ($chrome)"
    else
        fail "a) chrome --headless did not render a data: page"
    fi
fi

if ! command -v firefox >/dev/null 2>&1; then
    fail "b) no firefox (sudo apt install firefox): the second browser was not asked"
else
    mkdir -p "$dir/firefox-profile"
    timeout 90 firefox --headless --new-instance --no-remote --profile "$dir/firefox-profile" \
        --window-size=800,600 --screenshot "$dir/firefox.png" "file://$dir/page.html" >/dev/null 2>&1
    png=$(head -c 8 "$dir/firefox.png" 2>/dev/null | od -An -tx1 | tr -d ' \n')
    size=$(stat -c %s "$dir/firefox.png" 2>/dev/null || echo 0)
    if [ "$png" = 89504e470d0a1a0a ] && [ "$size" -gt 4000 ]; then
        pass "b) firefox --headless wrote a PNG of the page ($size bytes)"
    elif [ "$size" -gt 0 ]; then
        fail "b) firefox wrote $size bytes that are no PNG of the page (magic $png): a blank or error picture"
    else
        fail "b) firefox --headless wrote no screenshot at all"
    fi
fi

echo
if [ "$failures" -eq 0 ]; then
    echo "PASS — both browsers run with no display."
    exit 0
fi
echo "$failures FAIL"
exit 1
