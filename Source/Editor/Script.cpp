#include "Editor/Resources.h"

#include "Adventure/AdventureInterface.h"
#include "Core/Common/Identifier.h"
#include "Core/Text/Utf8.h"
#include "Resource/AssetPath.h"
#include "Script/Compiler/Lexer.h"
#include "Script/Compiler/TypeChecker.h"

#include <algorithm>
#include <array>
#include <set>

namespace schuimm::editor {
namespace {
using Token = script::TokenKind;
using Words = std::set<std::string, std::less<>>;

struct Vocabulary {
    Words types, names;
    std::map<std::string, std::string, std::less<>> calls;
    Vocabulary()
    {
        for (const auto& [word, kind] : script::keywords()) names.emplace(word);
        for (int i = 1; i <= static_cast<int>(script::ScriptType::Layer); ++i) {
            const auto type = static_cast<script::ScriptType>(i);
            if (type != script::ScriptType::Any && type != script::ScriptType::Enum)
                types.insert(script::toString(type));
        }
        names.insert(types.begin(), types.end());
        names.insert({"str", "range"});
        for (auto api : {&script::coreInterface(), &adventure::adventureInterface()}) {
            for (const auto& fn : api->functions) {
                if (fn.hidden) continue;
                names.insert(fn.name);
                auto& label = calls[fn.name];
                if (!label.empty()) label += '\n';
                label += script::formatSignature(fn);
            }
            for (const auto& e : api->enums) {
                names.insert(e.name);
                for (const auto& value : e.members) names.insert(e.name + "." + value);
            }
        }
    }
};

const Vocabulary& vocabulary()
{
    static const Vocabulary words;
    return words;
}

bool word(char c)
{
    return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           static_cast<unsigned char>(c) >= 128;
}

bool behaviour(std::string_view name)
{
    return name == "room" || name == "actor" || name == "item" || name == "interface";
}

Ink colourOf(const script::Token& token)
{
    const auto kind = token.kind;
    if (kind == Token::String) return Ink::String;
    if (kind == Token::Integer || kind == Token::Float) return Ink::Number;
    if (kind == Token::KwTrue || kind == Token::KwFalse || kind == Token::KwNone) return Ink::Literal;
    if (kind == Token::Identifier) {
        if (vocabulary().types.contains(token.lexeme)) return Ink::Type;
        if (vocabulary().calls.contains(token.lexeme)) return Ink::Native;
        return Ink::Plain;
    }
    return kind >= Token::KwFunc && kind <= Token::KwSpawn ? Ink::Keyword : Ink::Operator;
}
} // namespace

bool editable(std::string_view path)
{
    return classify(path) == Kind::Script || fold(path).ends_with(".json");
}

std::uint64_t sourceRevision(std::string_view text) { return fnv1a64(text); }

std::optional<std::size_t> sourceOffset(std::string_view text, const Problem& problem)
{
    if (!problem.hasTrustedLocation() || problem.line < 1 || problem.column < 1 ||
        (problem.revision && sourceRevision(text) != *problem.revision)) return {};
    std::size_t start = 0;
    for (int n = 1; n < problem.line; ++n) {
        const auto end = text.find_first_of("\r\n", start);
        if (end == text.npos) return {};
        start = end + (text.substr(end, 2) == "\r\n" ? 2 : 1);
    }
    const auto at = start + static_cast<std::size_t>(problem.column - 1);
    auto boundary = [&](std::size_t pos) {
        return pos == text.size() || (static_cast<unsigned char>(text[pos]) & 0xc0) != 0x80;
    };
    if (at > text.size() || at > text.find_first_of("\r\n", start) || problem.length > text.size() - at ||
        !boundary(at) || !boundary(at + problem.length)) return {};
    return at;
}

std::string signatures(std::string_view name)
{
    const auto& calls = vocabulary().calls;
    const auto it = calls.find(name);
    return it == calls.end() ? std::string{} : it->second;
}

bool namesEntity(Kind kind, std::string_view pointer)
{
    if (kind != Kind::Room && kind != Kind::Item && kind != Kind::Interface) return false;
    if (pointer == "/id") return true;
    if (kind == Kind::Item || !pointer.ends_with("/id")) return false;
    pointer.remove_suffix(3);
    const auto group = pointer.substr(0, pointer.rfind('/'));
    return group == "/layers" || group == "/objects" || (kind == Kind::Room && group == "/actors");
}

std::string entityNameProblem(const std::string& id)
{
    if (!isValidIdentifier(id)) return "Start the identifier with a letter or underscore. Use letters, digits and underscores.";
    const std::array<const script::NativeInterface*, 1> interfaces{&adventure::adventureInterface()};
    const auto used = [&](const char* what) {
        return "'" + id + "' is " + what + " in the script language, so nothing in the game can have that name. "
               "Choose another identifier.";
    };
    switch (script::checkExternalName(id, interfaces)) {
        case script::ExternalNameIssue::None: break;
        case script::ExternalNameIssue::Reserved: return used("a reserved word");
        case script::ExternalNameIssue::Function: return used("a built-in function");
        case script::ExternalNameIssue::Enum: return used("a built-in enum");
    }
    return {};
}

std::vector<std::string> suggestions(const ScriptInfo& info, std::string_view prefix)
{
    Words result;
    for (const auto& name : vocabulary().names)
        if (name.starts_with(prefix)) result.insert(name);
    for (const auto& entry : info.outline)
        if (entry.name.starts_with(prefix)) result.insert(entry.name);
    return {result.begin(), result.end()};
}

std::string nextIndent(std::string_view line)
{
    auto indent = std::string(line.substr(0, line.find_first_not_of(" \t")));
    if (line.size() > 256 * 1024) return indent;
    script::SourceFile file("", std::string(line));
    script::Diagnostics log;
    auto tokens = script::tokenize(file, log);
    for (auto it = tokens.rbegin(); it != tokens.rend(); ++it) {
        if (it->lexeme.empty()) continue;
        if (it->kind == Token::Colon) indent += '\t';
        break;
    }
    return indent;
}

ScriptInfo inspectScript(const std::string& path, const std::string& text)
{
    ScriptInfo out;
    out.revision = sourceRevision(text);
    // Bound transient token and diagnostic storage even for dense invalid input.
    if (text.size() > 256 * 1024) {
        out.issues.push_back({path, "Live analysis limited to 256 KiB. Editing remains available.", {}, 0, 0,
                              Origin::Lexer, Severity::Info, 0, out.revision});
        return out;
    }
    script::SourceFile file(path, text);
    script::Diagnostics log;
    const auto tokens = script::tokenize(file, log);
    for (const auto& d : log.all()) {
        const auto& at = d.range.begin;
        out.issues.push_back({path, d.message, {}, static_cast<int>(at.line), static_cast<int>(at.column),
                              Origin::Lexer, Severity::Error, d.range.end - at.offset, out.revision});
        if (out.issues.size() == 100) break;
    }

    out.folds.resize(file.lineCount());
    std::size_t consumed = 0;
    auto comments = [&](std::size_t end) {
        auto gap = std::string_view(text).substr(consumed, end - consumed);
        auto pos = gap.find('#');
        while (pos != gap.npos) {
            const auto stop = std::min(gap.size(), gap.find_first_of("\r\n", pos));
            out.spans.push_back({static_cast<int>(consumed + pos), static_cast<int>(consumed + stop), Ink::Comment});
            pos = gap.find('#', stop);
        }
    };
    // Only inspect declaration prefixes on logical lines. Layout tokens already
    // account for comments and continuation lines inside () and [].
    int depth = 0, owner = -1, previous = -1;
    bool first = true;
    Token declaration = Token::Invalid;
    for (const auto& token : tokens) {
        const auto k = token.kind;
        if (k == Token::Indent) { ++depth; continue; }
        if (k == Token::Dedent) { if (depth) --depth; continue; }
        if (k == Token::Newline) { first = true; declaration = Token::Invalid; continue; }
        if (token.lexeme.empty()) continue;
        const auto& at = token.range.begin;
        const int row = static_cast<int>(at.line) - 1;
        if (first) {
            if (previous >= 0) {
                auto& prior = out.folds[static_cast<std::size_t>(previous)];
                prior.header = depth > prior.level;
                for (int i = previous + 1; i < row; ++i)
                    out.folds[static_cast<std::size_t>(i)].level = std::max(prior.level, depth);
            }
            out.folds[static_cast<std::size_t>(row)].level = depth;
            previous = row;
            if (!depth) owner = -1;
        }
        const auto name = token.lexeme;
        auto ink = colourOf(token);
        auto symbol = [&](std::string kind) {
            ink = Ink::Declaration;
            out.outline.push_back({std::move(kind), std::string(name), row + 1, static_cast<int>(at.offset),
                                   depth == 0 ? -1 : owner});
        };
        if (k == Token::Identifier && declaration != Token::Invalid) {
            if (declaration == Token::KwFunc) symbol(depth ? "handler" : "func");
            if (declaration == Token::KwVar) symbol("var");
            if (declaration == Token::KwEnum || declaration == Token::KwObject) {
                symbol(declaration == Token::KwEnum ? "enum" : "object");
                owner = static_cast<int>(out.outline.size()) - 1;
            }
        } else if (first && !depth && behaviour(name)) {
            symbol("behaviour");
            owner = static_cast<int>(out.outline.size()) - 1;
        } else if (first && depth == 1 && owner >= 0 && out.outline[static_cast<std::size_t>(owner)].kind == "enum" &&
                   k == Token::Identifier) symbol("member");
        declaration = first && (!depth || (depth == 1 && owner >= 0)) ? k : Token::Invalid;
        first = first && k == Token::KwExtern;
        comments(at.offset);
        consumed = token.range.end;
        if (ink != Ink::Plain)
            out.spans.push_back({static_cast<int>(at.offset), static_cast<int>(consumed), ink});
    }
    comments(text.size());
    return out;
}

void Session::setCompilerProblems(std::uint64_t build, std::vector<Problem> reports)
{
    if (build < compilerBuild_) return;
    compilerBuild_ = build;
    std::erase_if(problems_, [](const auto& p) { return p.origin == Origin::Compiler; });
    for (auto& p : reports) {
        p.origin = Origin::Compiler;
        p.build = build;
        if (!p.property.empty() && p.revision && (docs_.contains(p.path) || index_.contains(p.path)) &&
            sourceRevision(source(p.path)) == p.revision)
            p.pointer = diagnosticPointer(model(p.path), p.property);
        problems_.push_back(std::move(p));
    }
    validateScripts();
}

void Session::validateScripts()
{
    std::erase_if(problems_, [&](const auto& p) {
        if (p.origin == Origin::Lexer) return true;
        if (p.origin != Origin::Compiler || !p.revision || !editable(p.path)) return false;
        const auto entry = index_.find(p.path);
        const bool available = docs_.contains(p.path) || (entry != index_.end() &&
            entry->second.kind != Kind::Folder && entry->second.issue.empty());
        return available && p.revision != sourceRevision(source(p.path));
    });
    for (auto& [name, doc] : docs_) {
        if (classify(name) != Kind::Script) continue;
        if (doc->script.revision != sourceRevision(doc->text)) doc->script = inspectScript(name, doc->text);
        for (auto issue : doc->script.issues) {
            issue.path = name;
            problems_.push_back(std::move(issue));
        }
    }
    ++revision_;
}

std::vector<Problem> Session::search(std::string term, bool matchCase, bool wholeWord,
                                     const std::function<bool()>& cancel) const
{
    std::vector<Problem> hits;
    if (term.empty() || term.find_first_of("\r\n") != term.npos) return hits;
    if (!matchCase) term = fold(term);
    auto scan = [&](const std::string& name) {
        if (cancel && cancel()) return false;
        const auto& original = source(name);
        if (!utf8::isValid(original) || original.find('\0') != original.npos) return true;
        const auto lower = matchCase ? std::string{} : fold(original);
        const std::string_view text = matchCase ? original : lower;
        const auto hash = sourceRevision(original);
        int line = 1;
        std::size_t start = 0;
        while (start < text.size()) {
            const auto end = std::min(text.size(), text.find_first_of("\r\n", start));
            const auto row = text.substr(start, end - start);
            for (auto pos = row.find(term); pos != row.npos; pos = row.find(term, pos + term.size())) {
                const auto after = pos + term.size();
                if (wholeWord && ((pos && word(row[pos - 1])) || (after < row.size() && word(row[after])))) continue;
                auto left = pos > 80 ? pos - 80 : 0;
                auto right = std::min({row.size(), after + 80, left + 320});
                while (left && (static_cast<unsigned char>(row[left]) & 0xc0) == 0x80) --left;
                while (right < row.size() && (static_cast<unsigned char>(row[right]) & 0xc0) == 0x80) ++right;
                hits.push_back({name, original.substr(start + left, right - left), {}, line, static_cast<int>(pos + 1),
                                Origin::Search, Severity::Info, term.size(), hash});
                if (hits.size() == 2000) return false;
            }
            start = end + (text.substr(end, 2) == "\r\n" ? 2 : 1);
            ++line;
        }
        return true;
    };
    for (const auto& [name, entry] : index_)
        if (entry.kind != Kind::Folder && editable(name) && !scan(name)) return hits;
    for (const auto& [name, doc] : docs_)
        if (doc->missing && !scan(name)) break;
    return hits;
}
} // namespace schuimm::editor
