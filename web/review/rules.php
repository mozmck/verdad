<?php
declare(strict_types=1);

/*
 * How the state of a verse is worked out from its records, and what a reviewer
 * gets to see. These are the rules of src/project/VerseState.cpp and
 * src/project/Reviewer.cpp in Verdad, and both must always give the same
 * answers. tests/ReviewServerTests.cpp compares them.
 *
 * A record is an array with the fields described in
 * doc/translation-project-design.md.
 */

const REASONS = ['meaning', 'grammar', 'term', 'style', 'tr_reading'];

function bodyText(array $record, string $name): string
{
    $value = $record['body'][$name] ?? '';
    return is_string($value) ? $value : '';
}

function isDecision(array $record): bool
{
    return $record['kind'] === 'review' || $record['kind'] === 'settle';
}

function hasAction(array $record, string $action): bool
{
    return $record['kind'] === 'review' && bodyText($record, 'action') === $action;
}

function normalized(string $text): string
{
    $out = Normalizer::normalize($text, Normalizer::FORM_C);
    return $out === false ? $text : $out;
}

/** The records by their IDs. */
function byId(array $records): array
{
    return array_column($records, null, 'id');
}

/**
 * The record that has the wording a record chose: itself, or the one it
 * accepted, however many steps away. Null for a flag or a rejection.
 */
function wordingRecord(array $record, array $byId): ?array
{
    if (hasAction($record, 'flag') || hasAction($record, 'reject')) return null;
    for ($steps = 0; $steps <= count($byId); ++$steps) {
        if (isset($record['body']['text'])) return $record;
        $record = $byId[bodyText($record, 'about')] ?? null;
        if ($record === null) return null;
    }
    return null;
}

/** The wording a decision chose, and the source text it was made from. */
function chosenWording(array $decision, array $byId): ?array
{
    if (hasAction($decision, 'flag') || hasAction($decision, 'reject')) return null;
    $source = bodyText($decision, 'source');
    $record = $decision;
    for ($steps = 0; $steps <= count($byId); ++$steps) {
        if ($source === '') $source = bodyText($record, 'source');
        if (isset($record['body']['text'])) {
            return ['text' => normalized(bodyText($record, 'text')), 'source' => $source];
        }
        $record = $byId[bodyText($record, 'about')] ?? null;
        if ($record === null) return null;
    }
    return null;
}

/** The wording that a decision is about, also for a flag or a rejection. */
function discussedWording(array $decision, array $byId): ?array
{
    if (!hasAction($decision, 'flag') && !hasAction($decision, 'reject')) {
        return chosenWording($decision, $byId);
    }
    $about = $byId[bodyText($decision, 'about')] ?? null;
    return $about === null ? null : chosenWording($about, $byId);
}

/** Whether a decision is for a rejected wording, or one made from it. */
function isOpposed(array $decision, array $rejected, array $byId): bool
{
    $record = $decision;
    for ($steps = 0; $steps <= count($byId); ++$steps) {
        $wording = discussedWording($record, $byId);
        if ($wording !== null && isset($rejected[$wording['text']])) return true;
        $record = $byId[bodyText($record, 'about')] ?? null;
        if ($record === null) return false;
    }
    return false;
}

/** Whether an important check failed on a wording, or on what it was made from. */
function failedCheck(array $decision, ?array $wording, array $byId, array $failedIds,
                     array $failedTexts): bool
{
    if (!$failedIds) return false;
    if ($wording !== null && isset($failedTexts[$wording['text']])) return true;
    $record = $decision;
    for ($steps = 0; $steps <= count($byId); ++$steps) {
        if (isset($failedIds[$record['id']])) return true;
        $record = $byId[bodyText($record, 'about')] ?? null;
        if ($record === null) return false;
    }
    return false;
}

/** IDs of the records that others replaced or answered, as keys. */
function replacedIds(array $records): array
{
    $out = [];
    foreach ($records as $record) {
        foreach ($record['replaces'] ?? [] as $id) $out[$id] = true;
        if ($record['kind'] !== 'draft') continue;
        foreach ($record['body']['answers'] ?? [] as $id) $out[$id] = true;
    }
    return $out;
}

/** The decisions that still count. */
function liveDecisions(array $records): array
{
    $replaced = replacedIds($records);
    return array_values(array_filter(
        $records, fn($record) => isDecision($record) && !isset($replaced[$record['id']])));
}

/** The wordings that somebody rejected and didn't accept after all, as keys. */
function rejectedTexts(array $records): array
{
    $byId = byId($records);
    $takenBack = [];
    foreach ($records as $record) {
        if (!isDecision($record)) continue;
        $wording = discussedWording($record, $byId);
        foreach ($record['replaces'] ?? [] as $id) {
            if ($wording === null || !isset($byId[$id])) continue;
            $before = discussedWording($byId[$id], $byId);
            if ($before !== null && $before['text'] === $wording['text']) $takenBack[$id] = true;
        }
    }
    $out = [];
    foreach ($records as $record) {
        if (!hasAction($record, 'reject') || isset($takenBack[$record['id']])) continue;
        $wording = discussedWording($record, $byId);
        if ($wording !== null) $out[$wording['text']] = true;
    }
    return $out;
}

/**
 * How many people have approved a verse, and how many have to. Somebody who
 * asked a question or rejected a draft hasn't approved it.
 */
function countApprovals(array $records, array $policy): array
{
    $byId = byId($records);
    $replaced = replacedIds($records);
    $failedIds = $failedTexts = $people = [];
    foreach ($records as $record) {
        if ($record['kind'] !== 'check' || isset($replaced[$record['id']]) ||
            bodyText($record, 'result') !== 'fail' ||
            ($record['body']['important'] ?? false) !== true) {
            continue;
        }
        $about = bodyText($record, 'about');
        $failedIds[$about] = true;
        $wording = isset($byId[$about]) ? chosenWording($byId[$about], $byId) : null;
        if ($wording !== null) $failedTexts[$wording['text']] = true;
    }
    $needed = $policy['reviewers'];
    foreach ($records as $record) {
        if (!isDecision($record) || isset($replaced[$record['id']]) ||
            hasAction($record, 'flag') || hasAction($record, 'reject')) {
            continue;
        }
        $people[$record['author']] = true;
        if (failedCheck($record, chosenWording($record, $byId), $byId, $failedIds, $failedTexts)) {
            $needed = max($policy['reviewers'], $policy['reviewers_flagged']);
        }
    }
    return [count($people), $needed];
}

/**
 * The state of a verse and its approved wording: ['approved', 'text'], or
 * another state and ''. An empty source means that the source text isn't known.
 */
function evaluateVerse(array $records, array $policy, string $source): array
{
    $byId = byId($records);
    $replaced = replacedIds($records);
    $texts = $people = $rejected = $decisions = [];
    $allRejected = $hasDraft = $flagged = $settled = $sourceChanged = false;
    foreach ($records as $record) {
        if ($record['kind'] === 'draft') $hasDraft = true;
        if (!isDecision($record) || isset($replaced[$record['id']])) continue;
        if (hasAction($record, 'reject')) {
            $about = discussedWording($record, $byId);
            if ($about !== null) $rejected[$about['text']] = true;
            else $allRejected = true;
            continue;
        }
        $wording = chosenWording($record, $byId);
        $people[$record['author']] = true;
        $flagged = $flagged || hasAction($record, 'flag');
        $settled = $settled || $record['kind'] === 'settle';
        if ($wording !== null) {
            $texts[$wording['text']] = true;
            if ($source !== '' && $wording['source'] !== $source) $sourceChanged = true;
        }
        $decisions[] = [$record, $wording];
    }

    // The first rule that applies gives the state.
    if (!$hasDraft && !$texts) return ['no_draft', ''];
    if ($sourceChanged) return ['recheck', ''];
    if (!$decisions) {
        if (!$rejected && !$allRejected) return ['to_review', ''];
        $everRejected = rejectedTexts($records);
        foreach ($allRejected ? [] : $records as $record) {
            if ($record['kind'] === 'draft' &&
                !isset($everRejected[normalized(bodyText($record, 'text'))])) {
                return ['to_review', ''];
            }
        }
        return ['redraft', ''];
    }
    $opposed = $allRejected;
    foreach ($decisions as [$record]) {
        $opposed = $opposed || isOpposed($record, $rejected, $byId);
    }
    if (count($texts) > 1 || $opposed || ($flagged && count($people) > 1)) {
        return ['to_settle', ''];
    }

    [$given, $needed] = countApprovals($records, $policy);
    if ($flagged || !$texts || (!$settled && $given < $needed)) {
        return ['second_review', ''];
    }
    return ['approved', (string)array_key_first($texts)];
}

/** The settings of all policy records that count; the stricter ones apply. */
function combinedPolicy(array $livePolicies): array
{
    $out = null;
    foreach ($livePolicies as $record) {
        $reviewers = $record['body']['reviewers'] ?? 1;
        $flagged = $record['body']['reviewers_flagged'] ?? 2;
        $out = ['reviewers' => max($out['reviewers'] ?? 0, $reviewers),
                'reviewers_flagged' => max($out['reviewers_flagged'] ?? 0, $flagged)];
    }
    return $out ?? ['reviewers' => 1, 'reviewers_flagged' => 2];
}

/** The people who have done more than reject a draft of a verse. */
function deciders(array $records): array
{
    $out = [];
    foreach (liveDecisions($records) as $record) {
        if (!hasAction($record, 'reject')) $out[$record['author']] = true;
    }
    return array_map('strval', array_keys($out));
}

/** Whether a verse waits for somebody, given the people who have decided. */
function waitsFor(string $person, string $state, array $deciders): bool
{
    return in_array($state, ['recheck', 'to_review', 'to_settle'], true) ||
           ($state === 'second_review' && !in_array($person, $deciders, true));
}

/**
 * Everything a reviewer needs to know about a verse. The decisions of others
 * are only counted, not shown, to somebody who still has to give a second
 * opinion.
 */
function lookAt(array $records, array $result, string $person, array $models): array
{
    [$state, $approvedText] = $result;
    $byId = byId($records);
    $live = byId(liveDecisions($records));
    $decided = in_array($person, deciders($records), true);
    $hideOthers = $state === 'second_review' && !$decided;
    $rejected = rejectedTexts($records);

    $mine = $approved = $mainDraft = '';
    $mainPlace = $hidden = 0;
    $wordings = $acceptedBy = $remarks = [];
    $put = function (array $record) use (&$wordings, $rejected, $models): void {
        $draft = $record['kind'] === 'draft';
        $run = bodyText($record, 'run');
        $wordings[$record['id']] = [
            'id' => $record['id'],
            'text' => bodyText($record, 'text'),
            'author' => $draft ? ($models[$run] ?? $run) : $record['author'],
            'made_at' => $record['made_at'],
            'draft' => $draft,
            'rejected' => isset($rejected[normalized(bodyText($record, 'text'))]),
            'accepted_by' => [],
            'problems' => [],
        ];
    };
    foreach ($records as $record) {
        $draft = $record['kind'] === 'draft';
        $counts = $draft || isset($live[$record['id']]);
        $byPerson = !$draft && $record['kind'] !== 'check';
        $wording = $counts ? wordingRecord($record, $byId) : null;

        // Flags and rejections are questions to the others, so they are shown.
        if ($byPerson && $wording !== null && $hideOthers) {
            ++$hidden;
            continue;
        }
        if ($wording !== null) {
            $id = $wording['id'];
            if ($record['author'] === $person) $mine = $id;
            if (bodyText($wording, 'text') === $approvedText) $approved = $id;
            if ($id === $record['id']) {
                $put($record);
                $place = $draft ? ($record['body']['place'] ?? 1) : 1;
                if ($draft && !$wordings[$id]['rejected'] &&
                    ($mainDraft === '' || $place <= $mainPlace)) {
                    $mainDraft = $id;
                    $mainPlace = $place;
                }
            } else {
                $acceptedBy[$id][] = $record['author'];
                // It may be an older edit that only this decision keeps.
                if (!isset($wordings[$id]) && $wording['kind'] !== 'draft') $put($wording);
            }
        }

        $kind = '';
        $text = bodyText($record, 'comment');
        $reasons = $record['body']['reasons'] ?? [];
        if ($record['kind'] === 'comment') {
            $kind = 'comment';
            $text = bodyText($record, 'text');
        } elseif ($counts && $record['kind'] === 'settle') {
            $kind = 'final';
            $text = bodyText($record, 'reason');
        } elseif ($counts && hasAction($record, 'flag')) {
            $kind = 'flag';
        } elseif (hasAction($record, 'reject')) {
            $kind = 'reject';  // also once it is answered: it explains the new draft
        } elseif ($counts && $byPerson && ($text !== '' || $reasons)) {
            $kind = 'decision';
        }
        if ($kind !== '') {
            $remarks[] = ['kind' => $kind, 'author' => $record['author'],
                          'made_at' => $record['made_at'], 'text' => $text,
                          'reasons' => $reasons];
        }
    }
    foreach ($acceptedBy as $id => $names) {
        if (isset($wordings[$id])) $wordings[$id]['accepted_by'] = $names;
    }
    foreach ($records as $record) {
        $about = bodyText($record, 'about');
        if ($record['kind'] !== 'check' || bodyText($record, 'result') === 'pass' ||
            !isset($wordings[$about])) {
            continue;
        }
        $wordings[$about]['problems'][] = ['serious' => bodyText($record, 'result') === 'fail',
                                           'message' => bodyText($record, 'message')];
    }
    $wordings = array_reverse(array_values($wordings));
    $start = $mine ?: $approved ?: $mainDraft ?: ($wordings[0]['id'] ?? '');
    return ['state' => $state, 'decided' => $decided, 'hidden' => $hidden, 'start' => $start,
            'wordings' => $wordings, 'remarks' => $remarks];
}

/**
 * Text in the form it is stored in, as cleanDraftText() in
 * src/project/DraftText.cpp does it: composed letters, single spaces, and in
 * Guaraní (gn) one kind of apostrophe for the glottal stop.
 */
function cleanText(string $text, string $language): string
{
    $text = normalized($text);
    if ($language === 'gn') {
        $letter = '[A-Za-z\x{C0}-\x{D6}\x{D8}-\x{F6}\x{F8}-\x{2AF}\x{1E00}-\x{1EFF}\x{303}]';
        $mark = '[\'`\x{B4}\x{2B9}\x{2BB}-\x{2BD}\x{2C8}\x{2018}\x{2019}\x{201B}\x{2032}]';
        $text = preg_replace("/(?<=$letter)$mark(?=$letter)/u", "'", $text);
    }
    $text = preg_replace('/[\x{200B}\x{FEFF}\x{AD}]+/u', '', $text);
    return trim(preg_replace('/[ \x09-\x0D\x{A0}\x{2028}\x{202F}]+/u', ' ', $text), ' ');
}

/**
 * The body and the replaced records of a new decision, or a string that says
 * why it can't be made. The action is approve, flag, reject, comment or settle.
 * Settling is the final decision of one person in place of everybody's.
 */
function makeDecision(array $records, string $person, string $action, string $about,
                      string $text, string $note, array $reasons, string $source,
                      string $language): array|string
{
    $base = byId($records)[$about] ?? null;
    if ($about !== '' && ($base === null || !isset($base['body']['text']) ||
                          $base['kind'] === 'comment')) {
        return 'This wording isn\'t there any more. Load the page again.';
    }
    $note = cleanText($note, '');
    if ($action === 'comment') {
        if ($note === '') return 'Write the comment first.';
        $body = ['text' => $note];
        if ($about !== '') $body['about'] = $about;
        return ['kind' => 'comment', 'body' => $body, 'replaces' => []];
    }

    $body = ['action' => $action];
    if ($about !== '') $body['about'] = $about;
    if ($action === 'approve' || $action === 'settle') {
        $clean = cleanText($text, $language);
        if ($clean === '') return 'There is no wording yet. Write one first.';
        $changed = $base === null || bodyText($base, 'text') !== $clean;
        if ($action === 'settle') {
            if ($note === '') return 'Give a reason for the final decision in the note.';
            $body = ['source' => $source, 'reason' => $note] +
                    ($changed ? ['text' => $clean] : ['about' => $about]);
            $replaces = array_column(liveDecisions($records), 'id');
            sort($replaces);
            return ['kind' => 'settle', 'body' => $body, 'replaces' => $replaces];
        }
        $body['action'] = $changed ? 'edit' : 'accept';
        $body['source'] = $source;
        if ($changed) $body['text'] = $clean;
    } elseif ($note === '') {
        return $action === 'flag' ? 'Write your question in the note first.'
                                  : 'Write in the note what is wrong with it first.';
    }
    if ($note !== '') $body['comment'] = $note;
    if ($reasons) $body['reasons'] = $reasons;

    // A new decision takes the place of this person's earlier ones. Only when
    // one draft after the other is rejected, all of that counts.
    $replaces = [];
    foreach (liveDecisions($records) as $decision) {
        if ($decision['kind'] === 'review' && $decision['author'] === $person &&
            !($action === 'reject' && hasAction($decision, 'reject') &&
              bodyText($decision, 'about') !== $about)) {
            $replaces[] = $decision['id'];
        }
    }
    sort($replaces);
    return ['kind' => 'review', 'body' => $body, 'replaces' => $replaces];
}
