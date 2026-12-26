def cut(p, a, b):
    s = open('../../src/' + p, encoding='utf-8').read()
    i = s.index(a)
    return s[i:s.index(b, i)]
open('out/cut_own.inc', 'w', encoding='utf-8').write(
    cut('build_mode.cpp', 'std::wstring own_dir() {', '// Component XML as the game writes it')
    + cut('build_mode.cpp', 'std::vector<std::array<double, 3>> g_dyn_copies;', '// ---- pulling a placed vehicle')
    + cut('files.inc', 'void trim_backups(', 'bool read_all('))
