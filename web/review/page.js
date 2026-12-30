'use strict';

const STATES = {
  no_draft: 'no draft', recheck: 'the source has changed', to_review: 'to review',
  to_settle: 'to settle', redraft: 'needs a new draft', second_review: 'needs a second review',
  approved: 'approved',
};
const REASONS = {
  meaning: 'Meaning', grammar: 'Grammar', term: 'Word choice', style: 'Style',
  tr_reading: 'Not as in the source',
};
const REMARKS = {
  flag: 'asks for another look', reject: 'rejected a draft', comment: 'comments',
  final: 'made a final decision', decision: 'decided',
};
const LETTERS = {gn: ['ã', 'ẽ', 'ĩ', 'õ', 'ũ', 'ỹ', 'g̃', 'ñ', 'á', 'é', 'í', 'ó', 'ú', 'ý', "'"]};
const STALE = 5 * 60 * 1000;  // milliseconds until others' work is fetched again

let work = null;      // the project, the person and the chapters
let chapter = null;   // the chapter that is shown
let openVerse = 0;
let loadedAt = 0;
let messageTimer = 0;
let message = [''];         // what "say" was asked to show
let shownUsers = null;      // the same for the list of users
const inMemory = new Map(); // unfinished work, if the browser can't store it

const byId = id => document.getElementById(id);

/** Make an element. Text is always put in as text, never as HTML. */
function make(tag, attributes = {}, ...children) {
  const out = document.createElement(tag);
  for (const [name, value] of Object.entries(attributes)) {
    if (name.startsWith('on')) out.addEventListener(name.slice(2), value);
    else if (value === true) out.setAttribute(name, '');
    else if (value !== false && value !== '') out.setAttribute(name, value);
  }
  out.append(...children.filter(child => child !== null && child !== ''));
  return out;
}

/**
 * Show a message, given in English. Good news goes away by itself. A problem
 * stays until something else happens.
 */
function say(text, bad = false, values = {}) {
  message = [text, bad, values];
  byId('message').textContent = filled(translated(text), values);
  byId('message').classList.toggle('bad', bad);
  clearTimeout(messageTimer);
  if (text && !bad) messageTimer = setTimeout(() => say(''), 6000);
}

/** Show one part of the page: enter, password, users or review. */
function show(view) {
  for (const one of ['enter', 'password', 'users', 'review']) byId(one).hidden = one !== view;
  showWhere();
  showAccount(false);
}

/** The project and the person at the top of the page. */
function showWhere() {
  const projects = Object.entries(work?.projects ?? {});
  document.title = work?.name ?? t('Translation Review');
  byId('name').textContent = document.title;
  byId('name').hidden = projects.length > 1;
  byId('project').hidden = projects.length < 2;
  byId('project').replaceChildren(...projects.map(([id, name]) =>
    make('option', {value: id, selected: id === work.project}, name)));
  byId('person').textContent = work?.person ?? '';
  byId('person').hidden = !work;
}

function showAccount(isShown) {
  byId('account').hidden = !isShown;
  byId('person').setAttribute('aria-expanded', String(isShown));
}

async function ask(what, body = null) {
  let reply;
  try {
    // Without the type, the firewall of a web host may take notes for an attack.
    reply = await fetch('api.php?do=' + what,
                        body ? {method: 'POST', body: JSON.stringify(body),
                                headers: {'Content-Type': 'application/json'}} : {});
  } catch {
    throw new Error('There is no connection. What you wrote is kept on this device.');
  }
  const value = await reply.json().catch(() => null);
  if (reply.status === 401) {
    work = chapter = null;
    show('enter');
  }
  if (!reply.ok || !value) {
    const problem = reply.status === 418 || reply.status === 403
      ? 'The firewall of the web server refused this. If there are quotation marks or ' +
        'semicolons in your note, try it without them.'
      : 'The server didn\'t answer properly. Try again.';
    throw Object.assign(new Error(value?.error ?? problem), {status: reply.status});
  }
  return value;
}

/** Do something slow and show what goes wrong. */
async function attempt(action) {
  try {
    await action();
  } catch (problem) {
    say(problem.message, true);
  }
}

// --- What somebody wrote but hasn't sent -------------------------------------

const keyOf = verse => `verdad:${work.project}:${work.person}:${verse}`;

function unfinished(verse) {
  try {
    return JSON.parse(localStorage.getItem(keyOf(verse)));
  } catch {
    return inMemory.get(keyOf(verse)) ?? null;
  }
}

function keepUnfinished(verse, value) {
  try {
    if (value) localStorage.setItem(keyOf(verse), JSON.stringify(value));
    else localStorage.removeItem(keyOf(verse));
  } catch {  // A private window may not allow it.
    inMemory.set(keyOf(verse), value);
  }
}

// --- Marking the words that differ ---------------------------------------------

/** A text with marks on the words that another text doesn't have there. */
function markedText(text, other) {
  const a = text.match(/\S+\s*/g) ?? [];
  const b = other.match(/\S+\s*/g) ?? [];
  const same = (i, j) => a[i].trim() === b[j].trim();
  const common = Array.from({length: a.length + 1}, () => new Array(b.length + 1).fill(0));
  for (let i = a.length - 1; i >= 0; --i) {
    for (let j = b.length - 1; j >= 0; --j) {
      common[i][j] = same(i, j) ? common[i + 1][j + 1] + 1
                                : Math.max(common[i + 1][j], common[i][j + 1]);
    }
  }
  // Marks are only in the way when most of the text is different.
  if (common[0][0] * 2 < Math.max(a.length, b.length)) return [text];
  const out = [];
  for (let i = 0, j = 0; i < a.length;) {
    if (j < b.length && same(i, j)) {
      out.push(a[i++]);
      ++j;
    } else if (j < b.length && common[i][j + 1] >= common[i + 1][j]) {
      ++j;
    } else {
      out.push(make('mark', {}, a[i].trimEnd()), a[i++].match(/\s*$/)[0]);
    }
  }
  return out;
}

// --- The list of verses ----------------------------------------------------------

const wordingOf = (item, id) => item.wordings.find(wording => wording.id === id);
const inLanguage = {get lang() { return work.language; }, translate: 'no'};
const isHebrew = verse => verse < 40000000;  // books 1 to 39
const bookName = number => BOOKS[language]?.[number - 1] ??
                           work.books.find(book => book.number === number)?.name ??
                           t('Book {number}', {number});

/** The approvals so far and those needed, if some are still missing, or null. */
function partlyApproved(item) {
  const [given, needed] = item.approvals ?? [0, 0];
  return item.state === 'second_review' && given > 0 && given < needed ? {given, needed} : null;
}

function stateText(item) {
  const count = partlyApproved(item);
  return count ? t('{given} of {needed} approvals', count) : t(STATES[item.state] ?? item.state);
}

/** Why the verse is in its state, and what to do. */
function explanation(item) {
  switch (item.state) {
    case 'no_draft': return t('There is no draft yet. You can write the verse here.');
    case 'recheck':
      return t('The source text was corrected after this verse was approved. Compare them, and ' +
               'approve the verse again.');
    case 'to_settle':
      return t('The reviewers chose different wordings, or a question was answered and the ' +
               'person who asked hasn\'t agreed yet. Approve the wording that should stay.');
    case 'redraft': return t('This verse waits for a new draft. You can also write it here.');
    case 'second_review': {
      const count = partlyApproved(item);
      const missing = count ? count.needed - count.given : 1;
      if (item.decided) {
        return missing > 1
          ? t('This verse waits for the reviews of {missing} other people.', {missing})
          : t('This verse waits for another person\'s review.');
      }
      if (!item.hidden) return t('Somebody asks for your opinion about this verse.');
      return count?.given > 1
        ? t('{given} people have reviewed this verse already. To get your own opinion, their ' +
            'decisions are shown only after yours.', count)
        : t('Somebody has reviewed this verse already. To get your own opinion, their decision ' +
            'is shown only after yours.');
    }
    default: return '';
  }
}

function showProgress() {
  const waiting = chapter.verses.filter(item => item.waits).length;
  const approved = chapter.verses.filter(item => item.state === 'approved').length;
  work.chapters.find(one => one.chapter === chapter.chapter).waiting = waiting;
  byId('progress').textContent = t(
    '{approved} of {all} verses approved, {waiting} waiting for you',
    {approved, all: chapter.verses.length, waiting});

  const here = Math.floor(chapter.chapter / 1000);
  const waitingIn = new Map();  // by book
  for (const one of work.chapters) {
    const book = Math.floor(one.chapter / 1000);
    waitingIn.set(book, (waitingIn.get(book) ?? 0) + one.waiting);
  }
  // The number is how many verses wait for this person.
  const option = (value, name, count, selected) =>
    make('option', {value, selected}, name + (count ? ` (${count})` : ''));
  byId('book').replaceChildren(...[...waitingIn].map(([book, count]) =>
    option(book, bookName(book), count, book === here)));
  byId('chapter').replaceChildren(...work.chapters
    .filter(one => Math.floor(one.chapter / 1000) === here)
    .map(one => option(one.chapter, String(one.chapter % 1000), one.waiting,
                       one.chapter === chapter.chapter)));
}

function verseElement(item) {
  const isOpen = item.verse === openVerse;
  const out = make('section', {
    id: 'v' + item.verse,
    class: 'verse' + (item.waits ? ' waits' : '') + (isOpen ? ' open' : ''),
  }, make('button', {
    class: 'row', type: 'button', 'aria-expanded': String(isOpen),
    onclick: () => open(isOpen ? 0 : item.verse),
  }, make('b', {}, String(item.verse % 1000)),
     make('span', {class: 'text', ...inLanguage}, wordingOf(item, item.start)?.text ?? ''),
     make('span', {class: 'state'}, stateText(item))));
  if (isOpen) out.append(detail(item));
  return out;
}

/** Show a verse again after something about it changed. */
function redraw(verse) {
  const item = chapter.verses.find(one => one.verse === verse);
  if (item) byId('v' + verse).replaceWith(verseElement(item));
}

function open(verse, scroll = false) {
  const before = openVerse;
  openVerse = verse;
  if (before) redraw(before);
  if (!verse) return;
  redraw(verse);
  const {top} = byId('v' + verse).getBoundingClientRect();
  if (scroll && (top < 0 || top > innerHeight / 2)) {
    byId('v' + verse).scrollIntoView({block: 'start'});
  }
}

async function openNext(after = 0) {
  const waiting = chapter.verses.filter(item => item.waits && item.verse !== after);
  const next = waiting.find(item => item.verse > after) ?? waiting[0];
  if (next) return open(next.verse, true);
  const other = work.chapters.find(one => one.waiting && one.chapter > chapter.chapter) ??
                work.chapters.find(one => one.waiting && one.chapter !== chapter.chapter);
  if (other) {
    await loadChapter(other.chapter);
    return openNext();
  }
  open(0);
  say('Nothing else is waiting for you. Thank you!');
}

// --- One verse ---------------------------------------------------------------------

function wordList(item) {
  const hebrew = isHebrew(item.verse);
  const words = item.words.map(([text, english, strong, more = {}]) => {
    const terms = chapter.terms[strong] ?? [];
    const gloss = more[language];
    return make('li', {title: language === 'en' ? more.definition ?? '' : ''},
      make('span', {class: 'source', lang: hebrew ? 'he' : 'grc', translate: 'no'}, text),
      make('span', {class: 'gloss', dir: 'ltr', lang: gloss ? language : 'en'},
           gloss ?? english),
      ...terms.map(term => make('span', {class: 'term', dir: 'ltr', title: term.note,
                                         ...inLanguage},
                                term.wording + (term.agreed ? '' : ' ?'))));
  });
  return make('ul', {class: 'words', dir: hebrew ? 'rtl' : 'ltr'}, ...words);
}

function remark(item) {
  const reasons = item.reasons.map(reason => t(REASONS[reason] ?? reason)).join(', ');
  return make('p', {class: 'remark'},
    make('b', {translate: 'no'}, item.author), ' ' + t(REMARKS[item.kind]),
    reasons ? ` (${reasons})` : '', item.text ? ': ' + item.text : '');
}

function detail(item) {
  const kept = unfinished(item.verse);
  const start = wordingOf(item, item.start);
  let base = wordingOf(item, kept ? kept.base : item.start) ?? start;
  const text = make('textarea', {...inLanguage, 'aria-label': t('Wording'), spellcheck: 'false'});
  const note = make('input', {type: 'text', maxlength: 2000,
                              placeholder: t('A note for the others and for the next draft'),
                              'aria-label': t('Note')});
  text.value = kept?.text ?? base?.text ?? '';
  note.value = kept?.note ?? '';
  const reasons = Object.entries(REASONS).map(([value, label]) => {
    const box = make('input', {type: 'checkbox', value});
    box.checked = kept?.reasons?.includes(value) ?? false;
    return make('label', {}, box, ' ' + t(label));
  });
  const chosen = () => reasons.map(label => label.firstChild).filter(box => box.checked)
                              .map(box => box.value);
  const isTouched = () => text.value !== (base?.text ?? '');
  const keep = () => keepUnfinished(
    item.verse, isTouched() || base !== start || note.value || chosen().length
    ? {base: base?.id ?? '', text: text.value, note: note.value, reasons: chosen()} : null);

  const wordings = make('div', {});
  const showWordings = () => wordings.replaceChildren(...item.wordings.map(one => make(
    'div', {class: 'wording' + (one.rejected ? ' rejected' : '')},
    make('p', {class: 'text', ...inLanguage},
         ...(base && one !== base ? markedText(one.text, base.text) : [one.text])),
    ...one.problems.map(problem => make(
      'p', {class: 'problem' + (problem.serious ? ' serious' : '')},
      translated(problem.message))),
    make('div', {class: 'by'},
      make('span', {}, (one.draft ? t('Draft by') : t('By')) + ' ',
           make('span', {translate: 'no'}, one.author), ', ' + one.made_at.slice(0, 10),
           one.rejected ? ', ' + t('rejected') : '',
           one.accepted_by.length ? `. ${t('Accepted by')} ${one.accepted_by.join(', ')}` : ''),
      make('button', {type: 'button', disabled: one === base, onclick: () => {
        if (isTouched() && !confirm(t('Replace what you wrote?'))) return;
        base = one;
        text.value = one.text;
        keep();
        showWordings();
      }}, one === base ? t('In use') : t('Use'))))));
  showWordings();

  const letters = make('div', {class: 'letters', translate: 'no'},
    ...(LETTERS[work.language] ?? []).map(letter => make('button', {
      type: 'button',
      onpointerdown: event => event.preventDefault(),  // the keyboard stays open
      onclick: () => {
        const to = document.activeElement === note ? note : text;
        to.focus();
        to.setRangeText(letter, to.selectionStart, to.selectionEnd, 'end');
        keep();
      },
    }, letter)));

  const actions = make('div', {class: 'actions'});
  const send = (action, done) => attempt(async () => {
    keep();
    actions.inert = true;
    try {
      const now = await ask('decide&project=' + work.project, {
        verse: item.verse, action, about: base?.id ?? '', text: text.value, note: note.value,
        reasons: chosen(),
      });
      keepUnfinished(item.verse, null);
      Object.assign(item, now);
    } finally {
      actions.inert = false;
    }
    showProgress();
    say(done, false, {verse: item.verse % 1000});
    // After a rejection there may be another model's draft of this verse.
    if (action === 'comment' || (action === 'reject' && item.waits)) redraw(item.verse);
    else await openNext(item.verse);
  });
  const button = (label, action, done, style = '') =>
    make('button', {type: 'button', class: style, onclick: () => send(action, done)},
         t(label));
  actions.append(
    button('Approve', 'approve', 'Verse {verse}: your decision is saved.', 'main'),
    button('Ask somebody', 'flag', 'Verse {verse}: somebody else will look at it.'),
    ...(base ? [button('Reject this draft', 'reject',
                       'Verse {verse}: the wording is rejected.')] : []),
    button('Save note only', 'comment', 'Verse {verse}: your note is saved.'));
  if (work.admin && ['to_settle', 'second_review'].includes(item.state)) {
    actions.append(make('button', {type: 'button', onclick: () => {
      if (!note.value.trim()) {
        note.focus();
        say('Write the reason for the final decision in the note first.', true);
      } else if (confirm(t('Approve this wording in place of what everybody decided ' +
                           'about this verse?'))) {
        send('settle', 'Verse {verse}: your final decision is saved.');
      }
    }}, t('Final decision')));
  }

  const why = explanation(item);
  return make('div', {class: 'detail', oninput: keep, onchange: keep, onkeydown: event => {
    if (event.key === 'Enter' && (event.ctrlKey || event.metaKey)) actions.firstChild.click();
  }},
    why ? make('p', {}, why) : null,
    make('h2', {}, isHebrew(item.verse) ? t('Hebrew, word by word') : t('Greek, word by word')),
    wordList(item),
    ...Object.entries(item.bibles).map(([name, verse]) => make(
      'p', {class: 'bible', translate: 'no'}, make('b', {}, name), verse)),
    ...(item.wordings.length ? [make('h2', {}, t('Wordings')), wordings] : []),
    ...(item.remarks.length ? [make('h2', {}, t('Notes')), ...item.remarks.map(remark)] : []),
    make('h2', {}, t('Your wording')), letters, text,
    make('h2', {}, t('Note')), note, make('fieldset', {class: 'reasons'}, ...reasons), actions);
}

// --- Loading -----------------------------------------------------------------------

async function loadChapter(number) {
  chapter = await ask(`show&project=${work.project}&chapter=${number}`);
  loadedAt = Date.now();
  if (Math.floor(openVerse / 1000) !== chapter.chapter) openVerse = 0;
  showChapter();
}

function showChapter() {
  showProgress();
  byId('verses').replaceChildren(...chapter.verses.map(verseElement));
  const terms = work.glossTerms?.[language] ?? work.glossTerms?.en;
  byId('notices').replaceChildren(
    ...work.bibles.map(bible => make('p', {}, `${bible.name}: ${bible.title}. ${bible.notice}`)),
    ...(terms ? [make('p', {}, t('Meanings of the words: {terms}', {terms}))] : []));
}

/** Show the project that the server sent after signing in. */
async function enterWork(value) {
  work = value;
  chapter = null;
  openVerse = 0;
  say('');
  show('review');
  byId('toUsers').hidden = !work.admin;
  byId('review').hidden = !work.chapters?.length;
  if (!work.chapters?.length) return say('There is nothing to review yet.');
  const first = work.chapters.find(one => one.waiting) ?? work.chapters[0];
  await loadChapter(first.chapter);
  if (first.waiting) await openNext();
}

/** The name of a request with the project that was used last on this device. */
function withProject(what) {
  try {
    return what + '&project=' + encodeURIComponent(localStorage.getItem('verdad:project') ?? '');
  } catch {
    return what;
  }
}

const linkInAddress = () => /^#(welcome\.[\w-]+)$/.exec(location.hash)?.[1] ?? '';

async function begin() {
  const link = linkInAddress();
  let trouble = '';
  try {
    if (link) return choosePassword((await ask('welcome', {link})).name, true);
  } catch (problem) {
    if (problem.status !== 401) throw problem;
    trouble = problem.message;
  }
  history.replaceState(null, '', location.pathname);
  try {
    await enterWork(await ask(withProject('start')));
  } catch (problem) {
    if (problem.status !== 401) throw problem;
    say(trouble, true);
  }
}

// --- Signing in, and the users ---------------------------------------------------

function onSubmit(id, action) {
  byId(id).addEventListener('submit', event => {
    event.preventDefault();
    const button = event.target.querySelector('.main');
    button.disabled = true;
    attempt(() => action(event.target.elements)).finally(() => { button.disabled = false; });
  });
}

function choosePassword(name, isNew = false) {
  const form = byId('password');
  form.reset();
  form.elements.name.value = name;
  form.elements.password.type = 'password';
  form.elements.old.required = !isNew;
  byId('old').hidden = isNew;
  byId('keepPassword').hidden = isNew;
  say('');
  show('password');
  form.elements[isNew ? 'password' : 'old'].focus();
}

function showUsers(users, name = '', link = '') {
  shownUsers = [users, name, link];
  const change = (action, one) => attempt(async () => {
    const now = await ask('user', {action, name: one});
    say('');
    showUsers(now.users, one, now.link);
  });
  const button = (label, action, one, question) => make('button', {type: 'button', onclick: () => {
    if (confirm(t(question, {name: one}))) change(action, one);
  }}, t(label));
  byId('list').replaceChildren(...users.map(({name: one, admin, seen, ready}) => make('li', {},
    make('b', {translate: 'no'}, one),
    make('span', {}, [admin ? t('administrator') : t('reviewer'),
                      !ready ? t('no password yet')
                             : seen ? t('last here {date}', {date: seen.slice(0, 10)})
                                    : t('never here')].join(', ')),
    one === work.person ? make('span', {}, t('you')) : make('div', {class: 'actions'},
      button('New link', 'link', one,
             'Make a link for {name} to choose a new password? An earlier link stops working.'),
      admin ? button('Make reviewer', 'reviewer', one,
                     'Should {name} no longer manage users and make final decisions?')
            : button('Make administrator', 'admin', one,
                     'Should {name} be able to manage users and make final decisions?'),
      button('Remove', 'remove', one, 'Remove {name}? They can\'t sign in any more. What they ' +
                                      'decided stays.')))));
  byId('newLink').replaceChildren();
  if (link) {
    const address = make('input', {type: 'text', readonly: true, 'aria-label': t('Link'),
                                   value: `${location.origin}${location.pathname}#${link}`,
                                   onfocus: event => event.target.select()});
    byId('newLink').append(make('div', {class: 'wording'},
      make('p', {}, t('Send this link to {name}. It opens the page where they choose their ' +
                      'password. It works once, within 30 days, and is shown only now.',
                      {name})),
      address,
      make('button', {type: 'button', class: 'main', onclick: () => attempt(async () => {
        address.select();
        await navigator.clipboard.writeText(address.value);
        say('The link is copied.');
      })}, t('Copy link'))));
    scrollTo(0, 0);
  }
  show('users');
}

onSubmit('enter', async ({name, password}) => {
  const value = await ask(withProject('enter'), {name: name.value, password: password.value});
  password.value = '';
  await enterWork(value);
});
onSubmit('password', async ({old, password}) => {
  const value = await ask(withProject('password'),
                          {link: linkInAddress(), old: old.value, password: password.value});
  byId('password').reset();
  history.replaceState(null, '', location.pathname);
  await enterWork(value);
  say('Your password is saved.');
});
byId('password').elements.see.addEventListener('change', event => {
  byId('password').elements.password.type = event.target.checked ? 'text' : 'password';
});
onSubmit('add', async ({name}) => {
  const now = await ask('user', {action: 'add', name: name.value});
  say('');
  showUsers(now.users, name.value.trim(), now.link);
  name.value = '';
});
byId('person').addEventListener('click', () => showAccount(byId('account').hidden));
byId('toUsers').addEventListener('click', () => attempt(async () => {
  const {users} = await ask('users');
  say('');
  showUsers(users);
}));
byId('toPassword').addEventListener('click', () => choosePassword(work.person));
for (const id of ['toReview', 'keepPassword']) {
  byId(id).addEventListener('click', () => attempt(async () => {
    await enterWork(await ask(withProject('start')));
  }));
}
byId('leave').addEventListener('click', () => attempt(async () => {
  await ask('leave', {});
  location.reload();
}));

// --- The language of the page ------------------------------------------------------

// The parts of the page that are always there, with their English.
const fixedTexts = [...document.querySelectorAll('[data-text]')]
  .map(element => [element, element.textContent]);
const fixedLabels = [...document.querySelectorAll('[aria-label]')]
  .map(element => [element, element.getAttribute('aria-label')]);

function useLanguage(chosen) {
  language = chosen;
  document.documentElement.lang = language;
  for (const [element, text] of fixedTexts) element.textContent = t(text);
  for (const [element, text] of fixedLabels) element.setAttribute('aria-label', t(text));
  byId('language').value = language;
  showWhere();
  if (chapter) showChapter();  // with what is unfinished in the open verse
  if (!byId('users').hidden) showUsers(...shownUsers);
  if (message[0]) say(...message);
}

byId('language').append(...Object.entries(LANGUAGES).map(([value, name]) =>
  make('option', {value, lang: value}, name)));
byId('language').addEventListener('change', event => {
  try {
    localStorage.setItem('verdad:language', event.target.value);
  } catch { /* A private window may not allow it. */ }
  useLanguage(event.target.value);
});
useLanguage(firstLanguage());

// --- Moving around -----------------------------------------------------------------

byId('project').addEventListener('change', event => attempt(async () => {
  try {
    localStorage.setItem('verdad:project', event.target.value);
  } catch { /* A private window may not allow it. */ }
  await enterWork(await ask('start&project=' + event.target.value));
}));
byId('book').addEventListener('change', event => attempt(async () => {
  say('');
  const inBook = work.chapters.filter(
    one => Math.floor(one.chapter / 1000) === Number(event.target.value));
  await loadChapter((inBook.find(one => one.waiting) ?? inBook[0]).chapter);
}));
byId('chapter').addEventListener('change', event => attempt(async () => {
  say('');
  await loadChapter(Number(event.target.value));
}));
byId('next').addEventListener('click', () => attempt(async () => {
  say('');
  if (chapter) await openNext(openVerse);
}));
window.addEventListener('hashchange', () => location.reload());
document.addEventListener('visibilitychange', () => {
  // Others may have worked in the meantime. Unfinished text is kept.
  if (!document.hidden && chapter && Date.now() - loadedAt > STALE) {
    attempt(() => loadChapter(chapter.chapter));
  }
});
attempt(begin);
