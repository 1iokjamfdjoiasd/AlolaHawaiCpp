// (0.9) several mods at once. The emulator's LayeredFS reads ONE folder per game (<load>\mods\<title id>\romfs\ and
// romfs_ext\). The library stays as before (<data>\mods\<game>\<ModName>\romfs\...); <data>\mods\<game>\ativos.txt lists
// the mods turned on, in order: the FIRST one wins when two change the same file. Before the ROM loads (and before
// Início > Reiniciar), the game BUILDS the folder the emulator reads from the mods on the list, with hard links (nothing
// is copied; a plain copy only when a link is not possible), and only when the list or a mod changed (a signature in
// porte_montado.txt). The built folder is removed only when it carries that mark: a mod of before (moved in by the old
// one-mod manager, porte_mod_nome.txt) or put there by hand goes back to the library and stays on.
// The launcher (Pokemon Alola PC.exe) edits the same ativos.txt. Included by main.cpp after the old mods code.
#pragma once
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace Mods {
namespace fs = std::filesystem;

inline const char* kMarca = "porte_montado.txt";
inline const char* kLista = "ativos.txt";

inline bool NomeSeguro(const std::string& n)
{
    if (n.empty() || n.size() > 120 || n == "." || n == "..") return false;
    for (unsigned char c : n)
        if (c < 32 || strchr("<>:\"/\\|?*", c)) return false;
    return n.back() != '.' && n.back() != ' ';
}

inline std::vector<std::string> LeAtivos(const fs::path& lib)
{
    std::vector<std::string> v;
    std::ifstream f(lib / kLista);
    for (std::string l; std::getline(f, l);)
    {
        if (l.rfind("\xEF\xBB\xBF", 0) == 0) l.erase(0, 3);   // (24/12: Notepad's mark, it hid the first mod)
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.empty() || l[0] == '#' || !NomeSeguro(l)) continue;
        if (std::find(v.begin(), v.end(), l) == v.end()) v.push_back(l);
    }
    return v;
}

inline bool GravaAtivos(const fs::path& lib, const std::vector<std::string>& v)
{
    std::error_code ec;
    fs::create_directories(lib, ec);
    const fs::path tmp = lib / "ativos.txt.tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        f << "# mods ligados, um por linha; o primeiro ganha quando dois mudam o mesmo arquivo (Alola PC)\n";
        for (const auto& n : v) f << n << "\n";
        if (!f.good()) return false;
    }
    fs::rename(tmp, lib / kLista, ec);
    return !ec;
}

inline bool TemRomfs(const fs::path& d)
{
    std::error_code ec;
    return fs::is_directory(d / "romfs", ec) || fs::is_directory(d / "romfs_ext", ec);
}

// every file a mod gives (relative to the mod folder: romfs\... and romfs_ext\...), with its size and time
struct Arquivo { fs::path rel; std::uintmax_t tam; long long quando; };
inline std::vector<Arquivo> ArquivosDe(const fs::path& mod)
{
    std::vector<Arquivo> v;
    for (const char* sub : { "romfs", "romfs_ext" })
    {
        std::error_code ec;
        const fs::path base = mod / sub;
        if (!fs::is_directory(base, ec)) continue;
        for (fs::recursive_directory_iterator it(base, ec), fim; !ec && it != fim; it.increment(ec))
        {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            const auto t = it->last_write_time(e2);
            v.push_back({ fs::relative(it->path(), mod, e2), it->file_size(e2), (long long)t.time_since_epoch().count() });
        }
    }
    return v;
}

// what the built folder depends on: the list and, per mod, its files' count, total size and newest time
inline std::string Assinatura(const fs::path& lib, const std::vector<std::string>& ativos)
{
    std::string s;
    for (const auto& n : ativos)
    {
        std::uintmax_t tam = 0;
        long long t = 0;
        const auto a = ArquivosDe(lib / fs::path(Widen(n)));
        for (const auto& x : a) { tam += x.tam; t = std::max(t, x.quando); }
        s += n + ":" + std::to_string(a.size()) + ":" + std::to_string(tam) + ":" + std::to_string(t) + "|";
    }
    return s;
}

inline std::string LeMarca(const fs::path& act)
{
    std::ifstream f(act / kMarca);
    std::string l;
    while (std::getline(f, l)) if (l.rfind("assinatura=", 0) == 0) return l.substr(11);
    return "";
}

// a folder in use that this manager did not build: back to the library (with its name, or a dated one) and on the list
inline void Migra(const fs::path& act, const fs::path& lib)
{
    std::error_code ec;
    if (!fs::exists(act, ec) || fs::exists(act / kMarca, ec)) return;
    std::string nome;
    { std::ifstream f(act / "porte_mod_nome.txt"); std::getline(f, nome); }
    while (!nome.empty() && (nome.back() == '\r' || nome.back() == ' ')) nome.pop_back();
    if (!NomeSeguro(nome)) { char b[48]; const time_t t = time(nullptr); strftime(b, sizeof(b), "mod_instalado_%Y%m%d_%H%M%S", localtime(&t)); nome = b; }
    fs::create_directories(lib, ec);
    fs::path dest = lib / fs::path(Widen(nome));
    for (int i = 2; fs::exists(dest, ec) && i < 100; i++) dest = lib / fs::path(Widen(nome + "_" + std::to_string(i)));
    fs::rename(act, dest, ec);
    if (ec) { fprintf(stderr, "mods: não deu para devolver o mod em uso à biblioteca (%s)\n", ec.message().c_str()); return; }
    fs::remove(dest / "porte_mod_nome.txt", ec);
    auto v = LeAtivos(lib);
    const std::string n = Narrow(dest.filename().wstring());
    v.erase(std::remove(v.begin(), v.end(), n), v.end());
    v.insert(v.begin(), n);
    GravaAtivos(lib, v);
    fprintf(stderr, "mods: o mod em uso voltou para a biblioteca como %s (continua ligado)\n", n.c_str());
}

struct Relato { int mods = 0, arquivos = 0, conflitos = 0, copias = 0; bool refeito = false, ok = true; };

// builds <act> from the list (nothing to do when the signature matches)
inline Relato Monta(const fs::path& act, const fs::path& lib)
{
    Relato r;
    std::error_code ec;
    Migra(act, lib);
    std::vector<std::string> ativos;
    for (const auto& n : LeAtivos(lib))
        if (TemRomfs(lib / fs::path(Widen(n)))) ativos.push_back(n);   // (gone / without romfs: skipped)
    r.mods = (int)ativos.size();
    const std::string sig = Assinatura(lib, ativos);
    if (fs::exists(act / kMarca, ec) && LeMarca(act) == sig) return r;   // (as it is)
    if (ativos.empty() && !fs::exists(act, ec)) return r;
    r.refeito = true;
    if (fs::exists(act / kMarca, ec)) fs::remove_all(act, ec);   // (only a folder this manager built)
    if (fs::exists(act, ec))
    {
        // (24/12) a file held by another program (antivirus, Explorer): what is left is still ours. Without the mark, the next start took it
        // for a mod put there by hand and turned it on in the library
        std::ofstream(act / kMarca) << "assinatura=refazer\n";
        r.ok = false;
        fprintf(stderr, "mods: a pasta em uso não pôde ser trocada (%s)\n", act.string().c_str());
        return r;
    }
    if (ativos.empty()) { fprintf(stderr, "mods: nenhum mod ligado (jogo original)\n"); return r; }
    fs::create_directories(act, ec);
    // the last of the list first: the ones above it replace what it gave (the first one wins)
    std::vector<fs::path> dado;   // the files already placed (to count the conflicts)
    for (auto it = ativos.rbegin(); it != ativos.rend(); ++it)
    {
        const fs::path mod = lib / fs::path(Widen(*it));
        for (const auto& a : ArquivosDe(mod))
        {
            const fs::path dst = act / a.rel;
            fs::create_directories(dst.parent_path(), ec);
            if (fs::exists(dst, ec)) { fs::remove(dst, ec); r.conflitos++; }
            else r.arquivos++;
            fs::create_hard_link(mod / a.rel, dst, ec);
            if (ec) { ec.clear(); fs::copy_file(mod / a.rel, dst, fs::copy_options::overwrite_existing, ec); r.copias++; if (ec) r.ok = false; }
        }
    }
    std::ofstream f(act / kMarca);
    f << "# pasta montada pelo Alola PC a partir de mods\\<jogo>\\ativos.txt: NAO edite aqui, edite os mods na biblioteca\n";
    for (const auto& n : ativos) f << "mod=" << n << "\n";
    f << "assinatura=" << (r.ok ? "" : "refazer;") << sig << "\n";   // (24/12: a file that did not go in - full disk... - is tried again next time)
    fprintf(stderr, "mods: pasta montada com %d mod(s): %d arquivos, %d substituídos por um mod acima, %d cópias\n", r.mods, r.arquivos, r.conflitos, r.copias);
    return r;
}

} // namespace Mods
