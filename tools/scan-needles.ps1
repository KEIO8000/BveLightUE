# Finding this PC's paths and names in files of any kind (dot-sourced by tools\make-dist.ps1 and
# tools\export-public.ps1).
# A file is read as one char per byte (Read-ScanText), so a word is looked for as the bytes it has in UTF-8
# and in UTF-16 LE - Japanese folder and user names as well as ASCII ones. Letters in either case; a path
# separator as \ or / or doubled (\\ in escaped text).
# A word shorter than 4 chars (a short user or PC name) would be found in every binary: it is looked for only as
# a whole path segment (\name\ or /name/), which is how a user's or a PC's name shows in a path.

function ConvertTo-ScanPattern([string]$Word) {
    $alts = foreach ($enc in [Text.Encoding]::UTF8, [Text.Encoding]::Unicode) {
        $hex = { param([string]$s) -join ($enc.GetBytes($s) | ForEach-Object { '\x{0:X2}' -f $_ }) }
        $sep = '(?:' + (& $hex '\') + '|' + (& $hex '/') + ')+'
        $body = -join ($Word.EnumerateRunes() | ForEach-Object {
            $t = $_.ToString()
            if ($t -eq '\' -or $t -eq '/') { $sep; return }
            $forms = @([Text.Rune]::ToLowerInvariant($_).ToString(), [Text.Rune]::ToUpperInvariant($_).ToString(), $t) |
                Select-Object -Unique
            $parts = $forms | ForEach-Object { & $hex $_ } | Select-Object -Unique
            if (@($parts).Count -gt 1) { '(?:' + ($parts -join '|') + ')' } else { $parts }
        })
        if ($Word.Length -lt 4) { $sep + $body + $sep } else { $body }
    }
    '(?:' + ($alts -join '|') + ')'
}

# The words worth looking for: empty ones dropped, each once (case ignored).
function Get-ScanWords([string[]]$Words) {
    $seen = @{}
    foreach ($w in $Words) {
        if (-not $w) { continue }
        $w = $w.Trim().TrimEnd('\', '/')
        if (-not $w -or $seen.ContainsKey($w.ToLowerInvariant())) { continue }
        $seen[$w.ToLowerInvariant()] = $true
        $w
    }
}

$script:ScanLatin1 = [Text.Encoding]::GetEncoding(28591)
function Read-ScanText([string]$Path) { $script:ScanLatin1.GetString([IO.File]::ReadAllBytes($Path)) }
