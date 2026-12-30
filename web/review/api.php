<?php
declare(strict_types=1);

/*
 * The server for reviewing a Verdad translation project in a browser. It keeps
 * a copy of the project's records and adds what people decide on the page.
 * Verdad fetches those records and sends its own.
 *
 * Every project is one SQLite file in a folder that the web server doesn't
 * show, and the users of the site are in another one. People sign in with a
 * name and a password, on the page or in Verdad. An administrator adds them,
 * and they choose the password themselves with a link that works once.
 *
 * Whoever runs the server uses the key in that folder in Verdad instead. It
 * allows everything. Run "php api.php" on the server to make it or to see it.
 */

require __DIR__ . '/rules.php';

const COOKIE = 'verdad_review';
const KINDS = ['run', 'draft', 'check', 'review', 'settle', 'comment', 'term', 'person',
               'assign', 'policy'];
const MOST_BYTES = 4000000;  // of records in one answer
const MOST_LETTERS = 5000;  // in a wording or a note
const PIECE = 200000;       // bytes of the source text that are sent at once
const DAY = 24 * 3600;
const SESSION_DAYS = 180;
const LINK_DAYS = 30;
const LEAST_PASSWORD = 8;   // characters
const MOST_PASSWORD = 72;   // bytes; the hash ignores what is beyond
const FAILURE_SECONDS = 900;  // that wrong passwords count

$folder = getenv('VERDAD_REVIEW_DATA') ?: dirname(__DIR__, 2) . '/verdad-review';
umask(0077);

if (PHP_SAPI === 'cli') {
    if (!is_dir($folder)) mkdir($folder, 0700, true);
    if (!is_file("$folder/key")) file_put_contents("$folder/key", secret(32) . "\n");
    echo "The key for Verdad is:\n", file_get_contents("$folder/key");
    exit;
}

ini_set('display_errors', '0');
ini_set('zlib.output_compression', '1');
header('Content-Type: application/json; charset=utf-8');
header('Cache-Control: no-store');
header('X-Content-Type-Options: nosniff');
set_exception_handler(function (Throwable $problem): void {
    error_log((string)$problem);
    fail(500, 'Something went wrong on the server. Try again later.');
});

// --- Answers and requests -----------------------------------------------------

function toJson(mixed $value): string
{
    return json_encode($value,
                       JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES | JSON_THROW_ON_ERROR);
}

function answer(array $value): never
{
    echo toJson($value);
    exit;
}

function fail(int $status, string $message, array $more = []): never
{
    http_response_code($status);
    answer(['error' => $message] + $more);
}

/** The JSON object that came with the request. */
function request(): array
{
    $value = json_decode(file_get_contents('php://input'), true);
    return is_array($value) ? $value : fail(400, 'The request can\'t be read.');
}

function textIn(array $request, string $name): string
{
    $value = $request[$name] ?? '';
    if (!is_string($value) || !mb_check_encoding($value, 'UTF-8') ||
        mb_strlen($value) > MOST_LETTERS) {
        fail(400, 'This text is too long or can\'t be read.');
    }
    return $value;
}

function secret(int $bytes): string
{
    return rtrim(strtr(base64_encode(random_bytes($bytes)), '+/', '-_'), '=');
}

function isId(mixed $value): bool
{
    return is_string($value) &&
           preg_match('/^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$/D', $value) === 1;
}

function newId(): string
{
    $bytes = random_bytes(16);
    $bytes[6] = chr(ord($bytes[6]) & 0x0F | 0x40);
    $bytes[8] = chr(ord($bytes[8]) & 0x3F | 0x80);
    return idFrom($bytes);
}

function idFrom(string $bytes): string
{
    return vsprintf('%s%s-%s-%s-%s-%s%s%s', str_split(bin2hex($bytes), 4));
}

// --- The project's file ---------------------------------------------------------

/** Open a file of the server, and make its tables if it is new. */
function openFile(string $name, string $tables): PDO
{
    global $folder;
    $db = new PDO("sqlite:$folder/$name.sqlite3");
    $db->exec('PRAGMA busy_timeout = 10000');
    if ((int)$db->query('PRAGMA user_version')->fetchColumn() !== 1) {
        $db->exec("BEGIN IMMEDIATE; $tables PRAGMA user_version = 1; COMMIT;");
    }
    return $db;
}

function openProject(string $id, bool $create = false): PDO
{
    global $folder;
    if (!isId($id) || (!$create && !is_file("$folder/$id.sqlite3"))) {
        fail(404, 'This project isn\'t on the server.', ['missing' => true]);
    }
    $db = openFile($id, '
        CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS records (
            seq   INTEGER PRIMARY KEY AUTOINCREMENT,
            id    TEXT NOT NULL UNIQUE,
            kind  TEXT NOT NULL,
            verse INTEGER,
            line  TEXT NOT NULL                 -- the record as JSON
        );
        CREATE INDEX IF NOT EXISTS records_by_verse ON records(verse);
        CREATE TABLE IF NOT EXISTS chapters (   -- what is shown beside the drafts
            chapter INTEGER PRIMARY KEY,        -- BBCCC
            mark    TEXT NOT NULL,              -- tells Verdad which contents these are
            verses  TEXT NOT NULL               -- JSON: by verse, the source and Bibles
        );
        CREATE TABLE IF NOT EXISTS states (     -- worked out from the records
            verse    INTEGER PRIMARY KEY,
            state    TEXT NOT NULL,
            text     TEXT NOT NULL,
            deciders TEXT NOT NULL
        );
        CREATE TABLE IF NOT EXISTS models (     -- which model made the drafts of a run
            run  TEXT PRIMARY KEY,
            name TEXT NOT NULL
        );');
    // Tells this file from another one that takes its place later.
    if (setting($db, 'copy') === '') {
        query($db, 'INSERT OR IGNORE INTO settings VALUES (?, ?)', ['copy', newId()]);
    }
    return $db;
}

function query(PDO $db, string $sql, array $values = []): PDOStatement
{
    $statement = $db->prepare($sql);
    $statement->execute($values);
    return $statement;
}

function setting(PDO $db, string $key): string
{
    return (string)query($db, 'SELECT value FROM settings WHERE key = ?', [$key])->fetchColumn();
}

function info(PDO $db): array
{
    return json_decode(setting($db, 'info') ?: '{}', true);
}

function lastPosition(PDO $db): int
{
    return (int)$db->query('SELECT max(seq) FROM records')->fetchColumn();
}

function decoded(iterable $lines): array
{
    $out = [];
    foreach ($lines as $line) $out[] = json_decode($line, true);
    return $out;
}

/** Records in order of arrival. */
function recordsOf(PDO $db, int $verse): array
{
    return decoded(query($db, 'SELECT line FROM records WHERE verse = ? ORDER BY seq', [$verse])
        ->fetchAll(PDO::FETCH_COLUMN));
}

/** Records of the whole project that nothing has replaced. */
function liveRecords(PDO $db, string $kind): array
{
    $records = decoded(query($db, 'SELECT line FROM records WHERE verse IS NULL AND kind = ? ' .
        'ORDER BY seq', [$kind])->fetchAll(PDO::FETCH_COLUMN));
    $replaced = replacedIds($records);
    return array_filter($records, fn($record) => !isset($replaced[$record['id']]));
}

/** The Greek or Hebrew words and the Bibles for each verse of a chapter. */
function chapterVerses(PDO $db, int $chapter): array
{
    $text = query($db, 'SELECT verses FROM chapters WHERE chapter = ?', [$chapter])->fetchColumn();
    return $text === false ? [] : json_decode($text, true);
}

/** Work out the states of some verses again. */
function updateStates(PDO $db, array $verses): void
{
    $policy = combinedPolicy(liveRecords($db, 'policy'));
    $verses = array_unique($verses);
    sort($verses);  // to keep only one chapter in memory
    $chapter = 0;
    foreach ($verses as $verse) {
        if (intdiv($verse, 1000) !== $chapter) {
            $chapter = intdiv($verse, 1000);
            $beside = chapterVerses($db, $chapter);
        }
        $records = recordsOf($db, $verse);
        [$state, $text] = evaluateVerse($records, $policy, $beside[$verse]['source'] ?? '');
        query($db, 'INSERT OR REPLACE INTO states VALUES (?, ?, ?, ?)',
              [$verse, $state, $text, toJson(deciders($records))]);
    }
}

function versesWithWork(PDO $db, int $first = 0, int $last = PHP_INT_MAX): array
{
    return query($db, 'SELECT DISTINCT verse FROM records WHERE verse BETWEEN ? AND ?',
                 [$first, $last])->fetchAll(PDO::FETCH_COLUMN);
}

function recordWith(PDO $db, string $id): ?array
{
    $line = query($db, 'SELECT line FROM records WHERE id = ?', [$id])->fetchColumn();
    return $line === false ? null : json_decode($line, true);
}

/** Keep a record that isn't here yet, and say what became of it. */
function keep(PDO $db, array $record, string $line): string
{
    $known = recordWith($db, $record['id']);
    if ($known) return sorted($known) === sorted($record) ? 'here' : 'different';
    query($db, 'INSERT INTO records (id, kind, verse, line) VALUES (?, ?, ?, ?)',
          [$record['id'], $record['kind'], $record['verse'], $line]);
    if ($record['kind'] === 'run') {
        // The records of runs hold every text that was sent, so they get big.
        $effort = bodyText($record, 'effort');
        query($db, 'INSERT OR IGNORE INTO models VALUES (?, ?)',
              [bodyText($record, 'run'),
               bodyText($record, 'model') . ($effort === '' ? '' : ", $effort thinking")]);
    }
    return 'added';
}

/** The same contents in one order, to compare them. */
function sorted(mixed $value): mixed
{
    if (!is_array($value)) return $value;
    if (!array_is_list($value)) ksort($value);
    return array_map('sorted', $value);
}

// --- Requests of Verdad ---------------------------------------------------------

function checkKey(): void
{
    global $folder;
    $key = is_file("$folder/key") ? trim(file_get_contents("$folder/key")) : '';
    if (strlen($key) < 20) fail(503, 'The server has no key yet. Run "php api.php" on it.');
    if (!hash_equals($key, $_SERVER['HTTP_X_VERDAD_KEY'] ?? '')) {
        fail(403, 'The server didn\'t accept the key.');
    }
}

/**
 * Who sends a request of Verdad: a user who is signed in there, or null for
 * somebody with the key, who may do everything.
 */
function sender(): ?array
{
    $secret = $_SERVER['HTTP_X_VERDAD_SESSION'] ?? '';
    if ($secret === '') {
        checkKey();
        return null;
    }
    $users = openUsers();
    $user = signedIn($users, $secret);
    // Whoever syncs now and then stays signed in.
    $until = time() + SESSION_DAYS * DAY;
    if (query($users, 'UPDATE sessions SET until = ? WHERE secret = ? AND until < ?',
              [$until, hash('sha256', $secret), $until - DAY])->rowCount() > 0) {
        noteVisit($users, $user);
    }
    return $user;
}

function mustManage(?array $sender): void
{
    if ($sender && !$sender['admin']) fail(403, 'Only an administrator can do this.');
}

/**
 * What the server has. The project's details come with the request. Only
 * somebody with the key can put a new project here.
 */
function status(string $project, ?array $sender): never
{
    $request = request();
    $db = openProject($project, ($request['create'] ?? false) === true && !$sender);
    $info = $request['info'] ?? [];
    if ($info) {
        mustManage($sender);
        $db->exec('BEGIN IMMEDIATE');
        query($db, 'INSERT OR REPLACE INTO settings VALUES (?, ?)',
              ['info', toJson($info + info($db))]);
        $db->exec('COMMIT');
    }
    answer(['copy' => setting($db, 'copy'),
            'last' => lastPosition($db),
            'name' => info($db)['name'] ?? '',
            'language' => info($db)['language'] ?? '',
            'manages' => !$sender || $sender['admin'],
            'source' => is_file(sourceFile($project)) ? setting($db, 'source') : '',
            'sourceSize' => (int)@filesize(sourceFile($project)),
            'sourceEdition' => (int)setting($db, 'source_edition'),
            'bibles' => info($db)['bibles'] ?? null,
            'chapters' => (object)$db->query('SELECT chapter, mark FROM chapters')
                ->fetchAll(PDO::FETCH_KEY_PAIR)]);
}

/** The records after a position, in the form they came in. */
function sendRecords(PDO $db): never
{
    $last = (int)($_GET['after'] ?? 0);
    $rows = query($db, 'SELECT seq, line FROM records WHERE seq > ? ORDER BY seq', [$last]);
    $lines = [];
    $more = false;
    for ($bytes = 0; !$more && $row = $rows->fetch(PDO::FETCH_NUM); $bytes += strlen($row[1])) {
        [$last, $lines[]] = $row;
        $more = $bytes > MOST_BYTES;
    }
    echo '{"last":', $last, ',"more":', $more ? 'true' : 'false',
        ',"records":[', implode(',', $lines), ']}';
    exit;
}

/** The source text of a project, packed, for computers that get the project. */
function sourceFile(string $project): string
{
    global $folder;
    return "$folder/$project.source.gz";
}

/** Send a piece of the source text, so that a slow connection can go on. */
function sendSource(string $project): never
{
    $file = sourceFile($project);
    if (!isId($project) || !is_file($file)) {
        fail(404, 'The Greek or Hebrew text of this project isn\'t on the server yet. Somebody ' .
                  'with the key has to sync first.');
    }
    ini_set('zlib.output_compression', '0');
    header('Content-Type: application/octet-stream');
    echo file_get_contents($file, false, null, max(0, (int)($_GET['from'] ?? 0)), PIECE);
    exit;
}

/**
 * Keep the next piece of the source text, and say how much is here. What is
 * here stays if the connection breaks, also for another day.
 */
function putSource(PDO $db, string $project): never
{
    global $folder;
    // An administrator who has an older text doesn't undo a newer one. Older
    // versions of Verdad don't say which one they have.
    $edition = (int)($_GET['edition'] ?? 0);
    if (is_file(sourceFile($project)) && $edition < (int)setting($db, 'source_edition')) {
        answer(['have' => (int)($_GET['size'] ?? 0), 'done' => true]);
    }
    $mark = (string)($_GET['mark'] ?? '');
    $packed = (string)($_GET['packed'] ?? '');  // identifies the packed file
    if (!preg_match('/^[0-9a-f]{40}$/D', $packed)) fail(400, 'The request can\'t be read.');
    $part = "$folder/$project.$packed.part";
    $file = fopen($part, 'c+b');
    flock($file, LOCK_EX);
    $have = fstat($file)['size'];
    $piece = $_FILES['piece']['tmp_name'] ?? '';  // none if Verdad only asks
    if ((int)($_GET['from'] ?? 0) === $have && is_uploaded_file($piece)) {
        fseek($file, $have);
        $have += stream_copy_to_stream(fopen($piece, 'rb'), $file);
    }
    fclose($file);
    if ($have < (int)($_GET['size'] ?? 0)) answer(['have' => $have]);

    $good = hash_file('sha1', $part) === $packed &&
            hash_file('sha1', "compress.zlib://$part") === $mark;
    if ($good) {
        rename($part, sourceFile($project));
        foreach (['source' => $mark, 'source_edition' => (string)$edition] as $key => $value) {
            query($db, 'INSERT OR REPLACE INTO settings VALUES (?, ?)', [$key, $value]);
        }
    }
    foreach (glob("$folder/$project.*.part") as $old) unlink($old);
    if (!$good) fail(400, 'The Greek or Hebrew text didn\'t arrive as it was sent.');
    answer(['have' => $have, 'done' => true]);
}

/** The ID that Verdad gives to a name (nameUuid in Digest.cpp). */
function nameId(string $name): string
{
    $space = hex2bin('31a4ed7197834711a640ebdce49c8224');
    $bytes = substr(sha1($space . $name, true), 0, 16);
    $bytes[6] = chr(ord($bytes[6]) & 0x0F | 0x50);
    $bytes[8] = chr(ord($bytes[8]) & 0x3F | 0x80);
    return idFrom($bytes);
}

/**
 * Whether a user made this record and may send it. Work of others that is on
 * the same computer has to come from them, or from somebody with the key.
 */
function isTheirs(PDO $db, array $record, array $user): bool
{
    $kind = $record['kind'];
    if (in_array($kind, ['settle', 'policy', 'assign'], true) && !$user['admin']) return false;
    $author = $record['author'];
    // A draft belongs to whoever started its run.
    if (in_array($kind, ['draft', 'check'], true) && str_starts_with($author, 'run:')) {
        $author = recordWith($db, nameId($author))['author'] ?? '';
    }
    if ($author !== $user['name']) return false;
    if (in_array($kind, ['settle', 'policy', 'term'], true)) return true;
    // Nobody can take back what somebody else decided.
    foreach ($record['replaces'] as $id) {
        if (!is_string($id) || (recordWith($db, $id)['author'] ?? '') !== $author) return false;
    }
    return true;
}

/**
 * Add records, one on each line. Verdad has checked them, and checks what it
 * gets from here, so only what this program relies on is checked again.
 */
function addRecords(PDO $db, ?array $sender): never
{
    $added = $refused = 0;
    $problems = $verses = [];
    $policy = false;
    $db->exec('BEGIN IMMEDIATE');
    foreach (explode("\n", file_get_contents('php://input')) as $line) {
        if (trim($line) === '') continue;
        $record = json_decode($line, true);
        $good = is_array($record) && isId($record['id'] ?? null) &&
                in_array($record['kind'] ?? null, KINDS, true) &&
                is_string($record['author'] ?? null) && is_string($record['made_at'] ?? null) &&
                is_array($record['body'] ?? null) && is_array($record['replaces'] ?? null) &&
                array_key_exists('verse', $record) &&
                ($record['verse'] === null || is_int($record['verse']));
        if ($good && $sender && !recordWith($db, $record['id']) &&
            !isTheirs($db, $record, $sender)) {
            ++$refused;
            continue;
        }
        $result = $good ? keep($db, $record, $line) : 'unreadable';
        if ($result === 'added') {
            ++$added;
            if ($record['verse'] !== null) $verses[] = $record['verse'];
            $policy = $policy || $record['kind'] === 'policy';
        } elseif ($result !== 'here') {
            $problems[] = $result === 'different'
                ? "The server has a different record with the ID {$record['id']}."
                : 'The server can\'t read one of the records. It may need a newer version of ' .
                  'the review page.';
        }
    }
    updateStates($db, $policy ? versesWithWork($db) : $verses);
    $db->exec('COMMIT');
    answer(['added' => $added, 'refused' => $refused, 'last' => lastPosition($db),
            'problems' => array_slice($problems, 0, 20)]);
}

/**
 * The verses of a chapter, with the words that are here already where those
 * have glosses in other languages and the new ones don't. An older version of
 * Verdad sends only the English.
 */
function withGlosses(array $verses, array $here): array
{
    foreach ($verses as $verse => $beside) {
        $known = $here[$verse] ?? [];
        if (!isset($beside['words'][0][3]) && isset($known['words'][0][3]) &&
            $known['source'] === ($beside['source'] ?? '')) {
            $verses[$verse]['words'] = $known['words'];
        }
    }
    return $verses;
}

function putChapter(PDO $db): never
{
    $request = request();
    $chapter = (int)($request['chapter'] ?? 0);
    if ($chapter < 1001 || !is_array($request['verses'] ?? null)) {
        fail(400, 'The chapter can\'t be read.');
    }
    $db->exec('BEGIN IMMEDIATE');
    $verses = withGlosses($request['verses'], chapterVerses($db, $chapter));
    query($db, 'INSERT OR REPLACE INTO chapters VALUES (?, ?, ?)',
          [$chapter, textIn($request, 'mark'), toJson((object)$verses)]);
    if ($request['glossTerms'] ?? []) {
        query($db, 'INSERT OR REPLACE INTO settings VALUES (?, ?)',
              ['gloss_terms', toJson($request['glossTerms'])]);
    }
    updateStates($db, versesWithWork($db, $chapter * 1000, $chapter * 1000 + 999));
    $db->exec('COMMIT');
    answer(['ok' => true]);
}

/** Whoever has the key can become an administrator, or get a new password. */
function administrator(): never
{
    $users = openUsers();
    $name = userName(request());
    query($users, 'INSERT INTO users (login, name, admin) VALUES (?, ?, 1) ' .
        'ON CONFLICT (login) DO UPDATE SET admin = 1', [loginOf($name), $name]);
    answer(['link' => newLink($users, loginOf($name))]);
}

// --- Users ------------------------------------------------------------------------

function openUsers(): PDO
{
    return openFile('users', '
        CREATE TABLE IF NOT EXISTS users (
            login    TEXT PRIMARY KEY,          -- the name in small letters
            name     TEXT NOT NULL,             -- the author of what this person decides
            password TEXT NOT NULL DEFAULT \'\', -- a hash, or empty until one is chosen
            admin    INTEGER NOT NULL DEFAULT 0,
            seen     TEXT NOT NULL DEFAULT \'\',
            link     TEXT NOT NULL DEFAULT \'\', -- a digest of the link for a new password
            until    INTEGER NOT NULL DEFAULT 0 -- when that link ends
        );
        CREATE TABLE IF NOT EXISTS sessions (
            secret TEXT PRIMARY KEY,            -- a digest of the cookie
            login  TEXT NOT NULL,
            until  INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS failures (login TEXT NOT NULL, ip TEXT NOT NULL,
                                             at INTEGER NOT NULL);');
}

function loginOf(string $name): string
{
    return mb_strtolower($name);
}

/** A name that can be the author of a decision. */
function userName(array $request): string
{
    $name = cleanText(textIn($request, 'name'), '');
    if ($name === '' || mb_strlen($name) > 100 || str_starts_with(loginOf($name), 'run:')) {
        fail(400, 'This name can\'t be used.');
    }
    return $name;
}

/** What the page puts behind its address for somebody to choose a password. */
function newLink(PDO $users, string $login): string
{
    $link = 'welcome.' . secret(24);
    query($users, 'UPDATE users SET link = ?, until = ? WHERE login = ?',
          [hash('sha256', $link), time() + LINK_DAYS * DAY, $login]);
    return $link;
}

function cookie(): string
{
    return (string)($_COOKIE[COOKIE] ?? '');
}

function setCookieTo(string $value): void
{
    setcookie(COOKIE, $value, [
        'expires' => $value === '' ? 1 : time() + SESSION_DAYS * DAY,
        'path' => rtrim(dirname($_SERVER['SCRIPT_NAME']), '/') . '/',
        'secure' => ($_SERVER['HTTPS'] ?? 'off') !== 'off',
        'httponly' => true,
        'samesite' => 'Strict',
    ]);
}

/** Sign a user in. The secret takes the place of the password from now on. */
function newSession(PDO $users, array $user): string
{
    $secret = secret(24);
    query($users, 'DELETE FROM sessions WHERE until < ?', [time()]);
    query($users, 'INSERT INTO sessions VALUES (?, ?, ?)',
          [hash('sha256', $secret), $user['login'], time() + SESSION_DAYS * DAY]);
    noteVisit($users, $user);
    return $secret;
}

function noteVisit(PDO $users, array $user): void
{
    query($users, 'UPDATE users SET seen = ? WHERE login = ?',
          [gmdate('Y-m-d\TH:i:s\Z'), $user['login']]);
}

/** The user who is signed in. */
function signedIn(PDO $users, string $secret): array
{
    $user = query($users, 'SELECT users.* FROM users JOIN sessions USING (login) ' .
        'WHERE sessions.secret = ? AND sessions.until > ?', [hash('sha256', $secret), time()])
        ->fetch(PDO::FETCH_ASSOC);
    return $user ?: fail(401, 'Please sign in.');
}

/** The user with the name and the password. Guessing is slowed down. */
function checkPassword(PDO $users): array
{
    $request = request();
    $login = loginOf(cleanText(textIn($request, 'name'), ''));
    $ip = $_SERVER['REMOTE_ADDR'] ?? '';
    query($users, 'DELETE FROM failures WHERE at < ?', [time() - FAILURE_SECONDS]);
    [$here, $all] = query($users, 'SELECT count(*) FILTER (WHERE ip = ?), ' .
        'count(*) FILTER (WHERE login = ?) FROM failures', [$ip, $login])->fetch(PDO::FETCH_NUM);
    if ($here >= 20 || $all >= 50) {
        fail(429, 'There were too many wrong passwords. Try again in 15 minutes.');
    }
    $user = query($users, 'SELECT * FROM users WHERE login = ?', [$login])
        ->fetch(PDO::FETCH_ASSOC);
    $password = textIn($request, 'password');
    $hash = $user['password'] ?? '';
    // An unknown name takes as long as a wrong password.
    if ($hash === '') password_hash('nobody', PASSWORD_DEFAULT);
    if ($hash === '' || !password_verify($password, $hash)) {
        query($users, 'INSERT INTO failures VALUES (?, ?, ?)', [$login, $ip, time()]);
        fail(401, 'This name and password don\'t belong together.');
    }
    return $user;
}

function linkOwner(PDO $users, string $link): array
{
    $user = query($users, 'SELECT * FROM users WHERE link = ? AND until > ?',
                  [hash('sha256', $link), time()])->fetch(PDO::FETCH_ASSOC);
    return $user ?: fail(401, 'This link was used already or is too old. If you have chosen a ' .
                              'password, sign in with it. Otherwise ask for a new link.');
}

/** Choose a password, with a link or with the password that it replaces. */
function choosePassword(PDO $users): array
{
    $request = request();
    $link = textIn($request, 'link');
    $user = $link === '' ? signedIn($users, cookie()) : linkOwner($users, $link);
    if ($link === '' && !password_verify(textIn($request, 'old'), $user['password'])) {
        fail(403, 'The old password isn\'t right.');
    }
    $password = textIn($request, 'password');
    if (mb_strlen($password) < LEAST_PASSWORD || strlen($password) > MOST_PASSWORD) {
        fail(400, 'The password must have at least ' . LEAST_PASSWORD . ' characters, and not ' .
                  'more than about ' . MOST_PASSWORD . '.');
    }
    query($users, 'UPDATE users SET password = ?, link = \'\', until = 0 WHERE login = ?',
          [password_hash($password, PASSWORD_DEFAULT), $user['login']]);
    query($users, 'DELETE FROM sessions WHERE login = ?', [$user['login']]);
    return $user;
}

function allUsers(PDO $users): array
{
    return $users->query('SELECT name, admin, seen, password <> \'\' AS ready FROM users ' .
        'ORDER BY login')->fetchAll(PDO::FETCH_ASSOC);
}

function mustBeAdmin(array $user): void
{
    if (!$user['admin']) fail(403, 'Only an administrator can do this.');
}

/** What an administrator does with a user: add, link, admin, reviewer, remove. */
function changeUser(PDO $users, array $me): never
{
    $request = request();
    $name = userName($request);
    $login = loginOf($name);
    $action = $request['action'] ?? '';
    $known = query($users, 'SELECT count(*) FROM users WHERE login = ?', [$login])
        ->fetchColumn() > 0;
    if ($action === 'add' && $known) fail(409, "There is a user with the name $name already.");
    if ($action !== 'add' && !$known) fail(404, "There is no user with the name $name.");
    if ($login === $me['login'] && $action !== 'link') {
        fail(400, 'Another administrator has to do this for you.');
    }
    $link = '';
    switch ($action) {
        case 'add':
            query($users, 'INSERT INTO users (login, name) VALUES (?, ?)', [$login, $name]);
            $link = newLink($users, $login);
            break;
        case 'link':
            $link = newLink($users, $login);
            break;
        case 'admin':
        case 'reviewer':
            query($users, 'UPDATE users SET admin = ? WHERE login = ?',
                  [$action === 'admin' ? 1 : 0, $login]);
            break;
        case 'remove':
            query($users, 'DELETE FROM sessions WHERE login = ?', [$login]);
            query($users, 'DELETE FROM users WHERE login = ?', [$login]);
            break;
        default:
            fail(400, 'The request can\'t be read.');
    }
    answer(['link' => $link, 'users' => allUsers($users)]);
}

// --- Requests of the page ---------------------------------------------------------

/** The names of the projects by their IDs. */
function projects(): array
{
    global $folder;
    $out = [];
    foreach (glob("$folder/*.sqlite3") as $path) {
        $id = basename($path, '.sqlite3');
        if (isId($id)) $out[$id] = info(openProject($id))['name'] ?? $id;
    }
    asort($out);
    return $out;
}

/** What there is to do in each chapter. */
function overview(PDO $users, array $user): never
{
    noteVisit($users, $user);
    $person = $user['name'];
    $me = ['person' => $person, 'admin' => (bool)$user['admin']];
    $projects = projects();
    $project = (string)($_GET['project'] ?? '');
    if (!isset($projects[$project])) $project = (string)array_key_first($projects);
    if ($project === '') answer($me + ['project' => '', 'projects' => (object)[]]);
    $db = openProject($project);
    $info = info($db);
    $chapters = [];
    foreach ($db->query('SELECT chapter FROM chapters ORDER BY chapter') as [$chapter]) {
        $chapters[$chapter] = ['chapter' => $chapter, 'waiting' => 0];
    }
    foreach ($db->query('SELECT verse, state, deciders FROM states') as $row) {
        $chapter = intdiv($row['verse'], 1000);
        if (!isset($chapters[$chapter])) continue;
        if (waitsFor($person, $row['state'], json_decode($row['deciders'], true))) {
            ++$chapters[$chapter]['waiting'];
        }
    }
    answer($me + ['project' => $project, 'projects' => $projects, 'name' => $projects[$project],
            'language' => $info['language'] ?? '', 'bibles' => $info['bibles'] ?? [],
            'books' => $info['books'] ?? [],
            'glossTerms' => json_decode(setting($db, 'gloss_terms') ?: '{}'),
            'chapters' => array_values($chapters)]);
}

function modelNames(PDO $db): array
{
    return $db->query('SELECT run, name FROM models')->fetchAll(PDO::FETCH_KEY_PAIR);
}

/** A verse as this person may see it. */
function verseFor(PDO $db, int $verse, string $person, array $models, array $policy): array
{
    $row = query($db, 'SELECT state, text, deciders FROM states WHERE verse = ?', [$verse])
        ->fetch(PDO::FETCH_NUM) ?: ['no_draft', '', '[]'];
    $records = recordsOf($db, $verse);
    // The approvals so far, and how many are needed.
    $approvals = $row[0] === 'second_review' ? countApprovals($records, $policy) : [0, 0];
    return ['verse' => $verse, 'approvals' => $approvals,
            'waits' => waitsFor($person, $row[0], json_decode($row[2], true))] +
           lookAt($records, [$row[0], $row[1]], $person, $models);
}

function showChapter(PDO $db, string $person): never
{
    $chapter = (int)($_GET['chapter'] ?? 0);
    $models = modelNames($db);
    $policy = combinedPolicy(liveRecords($db, 'policy'));
    $verses = [];
    foreach (chapterVerses($db, $chapter) as $verse => $beside) {
        $verses[] = verseFor($db, $verse, $person, $models, $policy) +
                    ['words' => $beside['words'] ?? [], 'bibles' => $beside['bibles'] ?? []];
    }
    if (!$verses) fail(404, 'This chapter isn\'t here yet.');
    $terms = [];
    foreach (liveRecords($db, 'term') as $term) {
        if (bodyText($term, 'status') === 'removed') continue;
        $terms[bodyText($term, 'strong')][] =
            ['wording' => bodyText($term, 'wording'), 'note' => bodyText($term, 'note'),
             'agreed' => bodyText($term, 'status') === 'approved'];
    }
    answer(['chapter' => $chapter, 'verses' => $verses, 'terms' => (object)$terms]);
}

function decide(PDO $db, array $user): never
{
    $request = request();
    $person = $user['name'];
    $verse = (int)($request['verse'] ?? 0);
    $action = $request['action'] ?? '';
    $reasons = $request['reasons'] ?? [];
    if ($action === 'settle') mustBeAdmin($user);
    if (!in_array($action, ['approve', 'flag', 'reject', 'comment', 'settle'], true) ||
        !is_array($reasons) || array_diff($reasons, REASONS)) {
        fail(400, 'The request can\'t be read.');
    }
    $source = chapterVerses($db, intdiv($verse, 1000))[$verse]['source'] ?? '';
    if ($source === '') fail(404, 'This verse isn\'t here yet.');

    $db->exec('BEGIN IMMEDIATE');
    $made = makeDecision(recordsOf($db, $verse), $person, $action, textIn($request, 'about'),
                         textIn($request, 'text'), textIn($request, 'note'),
                         array_values(array_unique($reasons)), $source,
                         info($db)['language'] ?? '');
    if (is_string($made)) fail(400, $made);
    $record = ['id' => newId(), 'kind' => $made['kind'], 'verse' => $verse, 'author' => $person,
               'made_at' => gmdate('Y-m-d\TH:i:s\Z'), 'replaces' => $made['replaces'],
               'body' => $made['body']];
    keep($db, $record, toJson($record));
    updateStates($db, [$verse]);
    $db->exec('COMMIT');
    answer(verseFor($db, $verse, $person, modelNames($db),
                    combinedPolicy(liveRecords($db, 'policy'))));
}

// --- Which request is it? -----------------------------------------------------------

$do = (string)($_GET['do'] ?? '');
$project = (string)($_GET['project'] ?? '');
$isPost = $_SERVER['REQUEST_METHOD'] === 'POST';
if ($isPost !== !in_array($do, ['records', 'projects', 'source', 'start', 'show', 'users'], true)) {
    fail(405, 'The request can\'t be read.');
}
if ($isPost && !in_array($_SERVER['HTTP_SEC_FETCH_SITE'] ?? 'same-origin', ['same-origin', 'none'],
                         true)) {
    fail(403, 'This request comes from another site.');
}
if (in_array($do, ['status', 'records', 'add', 'chapter', 'projects', 'source', 'putsource',
                   'administrator'], true)) {
    $sender = sender();
    if (in_array($do, ['chapter', 'putsource'], true)) mustManage($sender);
    if ($do === 'administrator') checkKey();
    match ($do) {
        'status' => status($project, $sender),
        'records' => sendRecords(openProject($project)),
        'add' => addRecords(openProject($project), $sender),
        'chapter' => putChapter(openProject($project)),
        'projects' => answer(['projects' => (object)projects()]),
        'source' => sendSource($project),
        'putsource' => putSource(openProject($project), $project),
        'administrator' => administrator(),
    };
}
$users = openUsers();
switch ($do) {
    case 'login':  // in Verdad
        $user = checkPassword($users);
        answer(['name' => $user['name'], 'session' => newSession($users, $user)]);
    case 'enter':  // on the page
        $user = checkPassword($users);
        setCookieTo(newSession($users, $user));
        overview($users, $user);
    case 'welcome':
        answer(['name' => linkOwner($users, textIn(request(), 'link'))['name']]);
    case 'password':
        $user = choosePassword($users);
        setCookieTo(newSession($users, $user));
        overview($users, $user);
    case 'leave':
        query($users, 'DELETE FROM sessions WHERE secret = ?', [hash('sha256', cookie())]);
        setCookieTo('');
        answer(['ok' => true]);
}
$user = signedIn($users, cookie());
switch ($do) {
    case 'start':
        overview($users, $user);
    case 'show':
        showChapter(openProject($project), $user['name']);
    case 'decide':
        decide(openProject($project), $user);
    case 'users':
        mustBeAdmin($user);
        answer(['users' => allUsers($users)]);
    case 'user':
        mustBeAdmin($user);
        changeUser($users, $user);
}
fail(404, 'The request can\'t be read.');
