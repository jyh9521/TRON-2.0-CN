#!/usr/bin/env python3
"""Check explicit task-report wording in project Markdown, not overall prose quality."""
import argparse
import json
from pathlib import Path, PurePosixPath
import re

from check_docs import iter_markdown


# Deliberately narrower than a ban on user/owner words: attribution is legitimate.
RULES = {
    'VOICE001': (r'(?:根据|按照|按|应)\s*用户(?:的)?(?:明确)?(?:要求|请求|指示|纠正|更正)(?!的)',
                 'State the project decision directly rather than reporting a user request.'),
    'VOICE002': (r'(?:已经|已|本轮|本次|这次)(?:为|替)用户(?:完成|修复|修改|添加|更新|实现|整理)',
                 'Describe the change, not work completed on behalf of the user.'),
    'VOICE003': (r'(?:(?:建议|请)用户(?:下一步|下一次|手动|重点|继续|先|进行)|用户(?:下一步|下一次)(?:应|需|只需|可以))',
                 'Address the reader directly or record the remaining verification.'),
    'VOICE004': (r'(?:交由|交付给|提供给)用户(?:测试|验收)',
                 'Describe the test arrangement rather than a task handoff to the user.'),
    'VOICE005': (r"\b(?:at|per) the (?:user|owner)['’]s request\b|\b(?:I|we) (?:have )?(?:completed|implemented|updated|fixed)\b[^.!?\n]{0,60}\bfor the (?:user|owner)\b",
                 'Use project-author voice rather than assistant-to-user reporting.'),
}
COMPILED = {key: re.compile(pattern, re.I) for key, (pattern, _) in RULES.items()}


def quote_content(line, limit=None):
    content, depth = line.expandtabs(4), 0
    while limit is None or depth < limit:
        match = re.match(r'^ {0,3}> ?', content)
        if not match:
            break
        content = content[match.end():]
        depth += 1
    return content, depth


def without_fenced_code(text):
    """Mask fenced examples, including quote/list containers, without losing lines."""
    result, fence = [], None
    for line in text.splitlines():
        if fence:
            token, depth, list_indent = fence
            # Only remove the known outer container; Markdown inside code is literal.
            content, quote_depth = quote_content(line, depth)
            indentation = len(content) - len(content.lstrip(' '))
            if quote_depth < depth or (list_indent and content.strip() and indentation < list_indent):
                # Leaving a quote/list also ends an unclosed fence in that container.
                fence = None
            else:
                closing = re.fullmatch(r' {0,3}(`{3,}|~{3,}) *', content[list_indent:])
                if (quote_depth == depth and closing and closing[1][0] == token[0]
                        and len(closing[1]) >= len(token)):
                    fence = None
                result.append('')
                continue
        content, quote_depth = quote_content(line)
        # A list marker can introduce a fence; subsequent code lines are indented.
        marker = re.match(r'^ {0,3}(?:[-+*]|[0-9]{1,9}[.)]) +', content)
        list_indent = marker.end() if marker else 0
        candidate = content[list_indent:]
        opening = re.match(r'^ {0,3}(`{3,}|~{3,})(.*)$', candidate)
        if opening and not (opening[1][0] == '`' and '`' in opening[2]):
            fence = (opening[1], quote_depth, list_indent)
            result.append('')
        else:
            result.append(line)
    return '\n'.join(result)


def visible_prose(text):
    """Keep line numbers while excluding code, comments and link destinations."""
    # Comments are removed first so their fence-like examples cannot open a fence.
    text = re.sub(r'<!--.*?-->', lambda m: re.sub(r'[^\n]', ' ', m.group()), text, flags=re.S)
    text = without_fenced_code(text)
    text = re.sub(r'`+[^`\n]*`+', '', text)
    text = re.sub(r'(!?\[[^\]\n]*\])\([^\n)]*\)', r'\1', text)
    text = re.sub(r'^[ \t]{0,3}\[[^\]\n]+\]:[^\n]*', '', text, flags=re.M)
    return re.sub(r'https?://[^\s<>]+', '', text)


def check_text(text, path):
    findings = []
    for number, line in enumerate(visible_prose(text).splitlines(), 1):
        for rule, pattern in COMPILED.items():
            match = pattern.search(line)
            if match:
                findings.append(dict(path=path, line=number, rule=rule,
                                     match=match.group(), message=RULES[rule][1]))
    return findings


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f'duplicate JSON key: {key}')
        result[key] = value
    return result


def load_exceptions(path):
    try:
        data = json.loads(path.read_text(encoding='utf-8'), object_pairs_hook=unique_object)
        if not isinstance(data, dict) or set(data) != {'schema', 'exceptions'}:
            raise ValueError('expected schema and exceptions fields')
        if type(data['schema']) is not int or data['schema'] != 1 or not isinstance(data['exceptions'], list):
            raise ValueError('expected schema 1 and an exceptions array')
        seen = set()
        for item in data['exceptions']:
            if not isinstance(item, dict) or set(item) != {'path', 'rule', 'text', 'reason'}:
                raise ValueError('each exception needs path, rule, text and reason')
            if any(not isinstance(v, str) or not v.strip() for v in item.values()):
                raise ValueError('exception fields must be nonempty strings')
            relative = PurePosixPath(item['path'])
            if (relative.is_absolute() or relative.as_posix() != item['path']
                    or '..' in relative.parts or any(c in item['path'] for c in '\\:*?[]')
                    or relative.suffix.lower() != '.md'):
                raise ValueError('exception path must be an exact repository-relative Markdown path')
            if item['rule'] not in RULES or '\n' in item['text'] or '\r' in item['text']:
                raise ValueError('exception needs a known rule and one exact complete line')
            key = (item['path'], item['rule'], item['text'].strip())
            if key in seen:
                raise ValueError('duplicate exception')
            seen.add(key)
        return data['exceptions']
    except (OSError, UnicodeError, ValueError) as error:
        raise ValueError(f'EXCEPTION {path}: {error}') from error


def check_tree(root, exceptions_path=None):
    root = root.resolve()
    if not root.is_dir():
        raise ValueError(f'not a document root directory: {root}')
    paths = iter_markdown(root)
    if not paths:
        raise ValueError(f'no Markdown documents found: {root}')
    if exceptions_path is None:
        default = root / 'assets/doc-voice-exceptions.json'
        exceptions = load_exceptions(default) if default.exists() else []
    else:
        exceptions = load_exceptions(exceptions_path)
    sources, findings = {}, []
    for path in paths:
        relative = path.relative_to(root).as_posix()
        if not path.resolve().is_relative_to(root):
            raise ValueError(f'document resolves outside root: {relative}')
        try:
            text = path.read_text(encoding='utf-8')
        except (OSError, UnicodeError) as error:
            raise ValueError(f'{relative}: {error}') from error
        sources[relative] = text.splitlines()
        findings.extend(check_text(text, relative))
    suppressed, errors = set(), []
    for item in exceptions:
        matches = [i for i, finding in enumerate(findings)
                   if finding['path'] == item['path'] and finding['rule'] == item['rule']
                   and sources[finding['path']][finding['line'] - 1].strip() == item['text'].strip()]
        if len(matches) != 1:
            errors.append(f"EXCEPTION {item['path']} {item['rule']}: expected one matching line, found {len(matches)}; review the entry")
        else:
            suppressed.add(matches[0])
    return dict(files=sorted(sources), findings=[f for i, f in enumerate(findings) if i not in suppressed],
                exceptions=len(suppressed), errors=errors)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', nargs='?', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--exceptions', type=Path, help='exact, reasoned exceptions JSON (default: ROOT/assets/doc-voice-exceptions.json when present)')
    args = parser.parse_args()
    try:
        result = check_tree(args.root, args.exceptions)
    except (OSError, UnicodeError, ValueError) as error:
        print(f'ERROR: {error}')
        return 2
    for finding in result['findings']:
        print(f"{finding['path']}:{finding['line']}: {finding['rule']}: {finding['message']} [{finding['match']}]")
    for error in result['errors']:
        print('ERROR: ' + error)
    status = 'FAIL' if result['findings'] or result['errors'] else 'PASS'
    print(f"DOC_VOICE {status}: files={len(result['files'])}; findings={len(result['findings'])}; exceptions={result['exceptions']}; errors={len(result['errors'])}")
    return 2 if result['errors'] else 1 if result['findings'] else 0


if __name__ == '__main__':
    raise SystemExit(main())
