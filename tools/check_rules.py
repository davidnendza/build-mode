# check_rules.py: what SWML's publishing checks (https://swml.kivts.net/publish) would find in src/. Expected finds are listed in
# KNOWN, with the reason in KNOWN; anything else makes it exit with 1.
import os, re, sys
root = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'src')
# (file, kind): how many finds there are. One more or less is reported.
KNOWN = {
    ('workshop.inc', 'function lookup'): 4,  # Steam's workshop titles, through the game's own steam_api64.dll
    ('build_mode.cpp', 'file change'): 11,    # the vehicle file the game spawns from; the list in the mod's own folder
    ('files.inc', 'file change'): 15,         # the vehicle the player saves; its backup in the mod's own folder
    ('mod_files.inc', 'file change'): 4,     # the files of parts from component mods
    ('build_mode.cpp', 'input'): 5,          # while building, clicks and keys go to the mod only
}
RULES = {
    'program': r'\b(CreateProcess\w*|ShellExecute\w*|WinExec|system)\s*\(',
    'code': r'\b(LoadLibrary\w*|VirtualAlloc\w*|CreateFileMapping\w*|MapViewOfFile\w*|PAGE_EXECUTE\w*)\b',
    'network': r'\b(WSA\w+|socket\s*\(|WinHttp\w+|Internet\w+|URLDownload\w+)',
    'system': r'\b(Reg(Set|Create|Delete)\w+|OpenSCManager\w*|SendInput|keybd_event|mouse_event|SetWindowsHook\w*|Nt[A-Z]\w+\s*\(|Zw[A-Z]\w+\s*\()',
    'build trick': r'#\s*pragma\s+(comment\s*\(\s*linker|section|code_seg|data_seg|init_seg)|__declspec\s*\(\s*(allocate|naked)|\b__asm|\bIsDebuggerPresent|#\s*(import|embed)\b|#\s*define\s+(if|for|while|return|const|int|void|class|struct|static)\b',
    'function lookup': r'GetModuleHandle\w*\s*\((?!\s*L?"opengl32\.dll")|GetProcAddress\s*\((?!dll,|GetModuleHandleW\(L"opengl32\.dll"\))|steam_host_detail::',
    'input': r'\b(SetCursorPos|ClipCursor|SetCapture|SetWindowLong\w*|hook_address\(base \+ k(KeyCb|MouseCb|ScrollCb|CursorPosCb|CursorMode)Rva)\b',
    'file change': r'\b(DeleteFile\w*|MoveFile\w*|CopyFile\w*|ReplaceFile\w*|CreateHardLink\w*|CreateSymbolicLink\w*|(Create|Remove)Directory\w*|SetCurrentDirectory\w*|WritePrivateProfile\w*)\s*\(|\b(CREATE_(ALWAYS|NEW)|OPEN_ALWAYS|TRUNCATE_EXISTING)\b|\b(ofstream|fstream|filesystem)\b|\bw?fopen\w*\([^\n]*"[wa]b?\+?"|\b_wfopen\w*\([^\n]*"[wa]b?\+?"',
}
bad = 0
for folder, _, names in os.walk(root):
    for n in sorted(names):
        raw = open(os.path.join(folder, n), 'rb').read()
        s = raw.decode('utf-8')
        found = []
        code = re.sub(r'//[^\n]*', '', s)
        for kind, rx in RULES.items():
            hits = [code.count('\n', 0, m.start()) + 1 for m in re.finditer(rx, code)]
            if hits: found.append((kind, '%d: line %s' % (len(hits), ', '.join(map(str, hits)))))
        if raw.startswith(b'\xef\xbb\xbf') or re.search('[\u00a0\u200b-\u200f\u202a-\u202e\u2060-\u2069\ufeff]', s): found.append(('invisible character', ''))
        if any(re.search(r' {80,}(?!\\$|//)\S', l) for l in s.splitlines()): found.append(('off-screen code', ''))
        if re.search(r'"(?:[^"\n]*?\\x[0-9a-fA-F]{2}){16,}', s): found.append(('escaped bytes', ''))
        if re.search(r"(?:'\w'\s*,\s*){3,}", code): found.append(('spelled-out word', ''))
        for m in re.finditer(r'(\w+)\s*(?:\[[^\]]*\]\s*)+=\s*\{(.*?)\};', s, re.S):
            k = len(re.findall(r'(?<![\w.])-?(?:0x[0-9a-fA-F]+|\d[\d.]*)', m[2]))
            if k > 16384: found.append(('number table', '%s: %d' % (m[1], k)))
        for inc in re.findall(r'#\s*include\s*"([^"]+)"', s):
            if '..' in inc or ':' in inc: found.append(('include', inc))
        for kind, where in found:
            known = KNOWN.get((n, kind)) == int(where.split(':')[0]) if (n, kind) in KNOWN else False
            bad += not known
            print('%-8s %-16s %-18s %s' % ('known' if known else 'PROBLEM', n, kind, where))
print('rules:', 'OK' if not bad else '%d to fix' % bad)
sys.exit(bad != 0)
