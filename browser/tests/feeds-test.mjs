#!/usr/bin/env node
// Test for the Feeds page (chrome://deck/feeds): the sites followed by RSS or Atom and
// what they published.
//
// Starts the built browser on a fresh test profile, and a small site of its own that
// serves feeds (well-formed ones and hostile ones) and counts who asked what. Checks:
//   opens     the page opens with no feeds
//   adds      an RSS feed by its address: title, items newest first, markup as plain text
//   atom      an Atom feed: the page links (not the feed's own), its dates, its order
//   finds     a site's address finds the feed the site names in its head
//   reads     opening an item opens the site in a new tab and marks it read; read and
//             unread; mark all read; the unread list keeps a row that was just read
//   news      "Check now": a site that says "nothing new" costs no items; a new item
//             arrives unread and the old ones stay read; a site in trouble keeps its
//             items and says so; no cookie is ever sent
//   hostile   tags, scripts and odd links in a feed are text or dropped; a feed that
//             points at other files (XXE) reads nothing
//   refuses   what is not a feed, too big, not a web address, blocked (asked or sent on
//             to), or not there: an answer in words, nothing added, the blocked site
//             never asked
//   imports   a list from another reader (OPML) adds what is new; the page's own list
//             of feeds is valid OPML
//   names     a feed renamed keeps its name through a check; one removed is gone
//   later     "Read later" puts an item on the reading list
//   goes      "Feeds" in the command palette opens this page
//   stays     after a restart everything is there, read marks too
//
//   node feeds-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9341]
//                       [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs Node 22+. Free, local: nothing leaves this PC.

import { existsSync, mkdirSync, readFileSync } from 'node:fs';
import http from 'node:http';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, Report, arg, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\feeds-${STAMP}`);
const PORT = Number(arg('port', '9341'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const SITE_PORT = 8442;
const NEWS = `http://news.localhost:${SITE_PORT}`;
const LOG = `http://log.localhost:${SITE_PORT}`;
const BLOCKED = `http://blocked.localhost:${SITE_PORT}`;
const FEEDS = 'chrome://deck/feeds';
const FILE = path.join(PROFILE, 'Default', 'Deck Feeds.json');

// ---- The site ---------------------------------------------------------------

const ago = (hours) => new Date(Date.now() - hours * 3600000);
const site = {
  asked: [],          // {host, path, cookie, etag}
  version: 1,         // of /changing.xml
  status: 200,        // of /changing.xml
  answered304: 0,
};
const RSS = () => `<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0" xmlns:atom="http://www.w3.org/2005/Atom" xmlns:content="http://purl.org/rss/1.0/modules/content/" xmlns:dc="http://purl.org/dc/elements/1.1/">
<channel>
  <title>Harbour News</title>
  <atom:link rel="self" href="${NEWS}/rss.xml"/>
  <link>${NEWS}/</link>
  <description>News from the harbour</description>
  <item>
    <title>Second &amp; older</title>
    <link>/a/2</link>
    <guid isPermaLink="false">harbour-2</guid>
    <pubDate>${ago(26).toUTCString()}</pubDate>
    <description>&lt;p&gt;The second body.&lt;/p&gt;</description>
  </item>
  <item>
    <title>First &amp; foremost</title>
    <link>${NEWS}/a/1</link>
    <guid>${NEWS}/a/1</guid>
    <pubDate>${ago(2).toUTCString()}</pubDate>
    <description><![CDATA[<p>Hello <b>bold</b> world.</p><script>window.pwned = 1</script><img src=x onerror="window.pwned=2"><p>Second   paragraph&nbsp;here &#8212; done.</p>]]></description>
  </item>
  <item>
    <guid isPermaLink="false">harbour-3</guid>
    <dc:date>${ago(50).toISOString()}</dc:date>
    <description>Just a note without a title.</description>
  </item>
</channel>
</rss>`;
const ATOM = () => `<?xml version="1.0" encoding="utf-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title type="text">Deck Log</title>
  <link rel="self" type="application/atom+xml" href="${LOG}/atom.xml"/>
  <link rel="alternate" type="text/html" href="${LOG}/"/>
  <id>urn:deck-log</id>
  <updated>${ago(1).toISOString()}</updated>
  <entry>
    <title>Older entry</title>
    <id>urn:deck-log:1</id>
    <link rel="enclosure" href="${LOG}/file.mp3"/>
    <link rel="alternate" href="${LOG}/a/older"/>
    <updated>${ago(30).toISOString().replace('Z', '+00:00')}</updated>
    <summary>The older summary.</summary>
  </entry>
  <entry>
    <title type="html">Newer &lt;em&gt;entry&lt;/em&gt;</title>
    <id>urn:deck-log:2</id>
    <link href="/a/newer"/>
    <published>${ago(3).toISOString().replace(/\.\d+Z$/, 'Z')}</published>
    <content type="xhtml"><div xmlns="http://www.w3.org/1999/xhtml"><p>Written in <b>xhtml</b>.</p><p>Two paragraphs.</p></div></content>
  </entry>
</feed>`;
const FOUND = () => `<?xml version="1.0"?><rss version="2.0"><channel><title>Found By Its Site</title><link>${NEWS}/site/</link>
  <item><title>Only one</title><link>${NEWS}/a/only</link><pubDate>${ago(5).toUTCString()}</pubDate></item></channel></rss>`;
const CHANGING = () => `<?xml version="1.0"?><rss version="2.0"><channel><title>Changing</title><link>${NEWS}/</link>
  ${site.version > 1 ? `<item><title>Brand new</title><link>${NEWS}/a/new</link><guid>c-2</guid><pubDate>${ago(0.1).toUTCString()}</pubDate></item>` : ''}
  <item><title>There from the start</title><link>${NEWS}/a/start</link><guid>c-1</guid><pubDate>${ago(9).toUTCString()}</pubDate></item></channel></rss>`;
const HOSTILE = () => `<?xml version="1.0"?>
<rss version="2.0"><channel><title>&lt;script&gt;window.pwned = 5&lt;/script&gt;Hostile &lt;b&gt;feed&lt;/b&gt;</title><link>javascript:alert(1)</link>
  <item><title>&lt;img src=x onerror="window.pwned=3"&gt;Tagged title</title><link>javascript:window.pwned=4</link><guid isPermaLink="false">h-1</guid>
    <description>&lt;iframe src="javascript:window.pwned=6"&gt;&lt;/iframe&gt;&lt;a href="javascript:window.pwned=7"&gt;click&lt;/a&gt; &amp;lt;b&amp;gt;kept as text&amp;lt;/b&amp;gt;</description></item>
  <item><title>A file link</title><link>file:///c:/windows/win.ini</link><guid isPermaLink="false">h-2</guid><description>Nothing here.</description></item>
  <item><title>A chrome link</title><link>chrome://settings/</link><guid>chrome://settings/</guid></item>
</channel></rss>`;
const XXE = () => `<?xml version="1.0"?>
<!DOCTYPE rss [ <!ENTITY xxe SYSTEM "${NEWS}/secret"> <!ENTITY win SYSTEM "file:///c:/windows/win.ini"> <!ENTITY big "aaaaaaaaaaaaaaaaaaaa"> ]>
<rss version="2.0"><channel><title>Pulls files in</title><link>${NEWS}/</link>
  <item><title>Reads a file</title><link>${NEWS}/a/x</link><description>Before &xxe;&win; after.</description></item></channel></rss>`;
const HUGE = () => `<?xml version="1.0"?><rss version="2.0"><channel><title>Huge</title><link>${NEWS}/</link>${
  `<item><title>${'x'.repeat(200)}</title><link>${NEWS}/a/1</link><description>${'word '.repeat(600)}</description></item>`.repeat(900)}</channel></rss>`;

const server = http.createServer((req, res) => {
  const host = (req.headers.host || '').split(':')[0];
  const url = new URL(req.url, `http://${req.headers.host}`);
  site.asked.push({ host, path: url.pathname, cookie: req.headers.cookie || '', etag: req.headers['if-none-match'] || '' });
  const send = (status, type, body, more = {}) => { res.writeHead(status, { 'Content-Type': type, 'Cache-Control': 'no-store', ...more }); res.end(body); };
  const xml = 'application/xml; charset=utf-8';
  if (url.pathname === '/rss.xml') return send(200, 'application/rss+xml; charset=utf-8', RSS());
  if (url.pathname === '/atom.xml') return send(200, 'application/atom+xml; charset=utf-8', ATOM());
  if (url.pathname === '/found.xml') return send(200, xml, FOUND());
  if (url.pathname === '/site/') {
    return send(200, 'text/html; charset=utf-8', `<!doctype html><html><head><title>A site</title>
      <link rel="stylesheet" href="/style.css"><link rel="alternate" type="text/plain" href="/not-this">
      <LINK REL='alternate' TYPE='application/rss+xml' title="The feed" HREF='/found.xml?a=1&amp;b=2'></head><body>A site that names its feed.</body></html>`);
  }
  if (url.pathname === '/changing.xml') {
    if (site.status !== 200) return send(site.status, 'text/plain', 'trouble');
    const tag = `"v${site.version}"`;
    if (req.headers['if-none-match'] === tag) { site.answered304++; res.writeHead(304, { ETag: tag }); return res.end(); }
    return send(200, xml, CHANGING(), { ETag: tag });
  }
  if (url.pathname === '/hostile.xml') return send(200, xml, HOSTILE());
  if (url.pathname === '/xxe.xml') return send(200, xml, XXE());
  if (url.pathname === '/huge.xml') return send(200, xml, HUGE());
  if (url.pathname === '/plain') return send(200, 'text/plain', 'Nothing like a feed, and no page that names one.');
  if (url.pathname === '/to-blocked.xml') { res.writeHead(302, { Location: `${BLOCKED}/rss.xml` }); return res.end(); }
  if (url.pathname === '/secret') return send(200, 'text/plain', 'TOP-SECRET');
  if (url.pathname.startsWith('/a/')) {
    return send(200, 'text/html; charset=utf-8', `<!doctype html><title>Article ${url.pathname}</title><body>Article ${url.pathname}</body>`,
        { 'Set-Cookie': 'seen=1; Path=/; Max-Age=3600' });
  }
  return send(404, 'text/plain', 'not here');
});

// ---- The test ----------------------------------------------------------------

async function main() {
  mkdirSync(OUT, { recursive: true });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-feeds`) });
  await new Promise((resolve, reject) => { server.once('error', reject); server.listen(SITE_PORT, '127.0.0.1', resolve); });

  let page = null;
  const state = () => b.evaluate(page, 'window.mastFeedsState()');
  const say = (message, ...args) => b.evaluate(page, `chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)}); 0`);
  // A message that the page's `fn` answers; the answer (its first argument, or all of them).
  const ask = (fn, message, ...args) => b.evaluate(page, `new Promise((resolve, reject) => {
    const old = window[${JSON.stringify(fn)}];
    const timer = setTimeout(() => { window[${JSON.stringify(fn)}] = old; reject(new Error('no answer to ${message}')); }, 45000);
    window[${JSON.stringify(fn)}] = (...answer) => {
      clearTimeout(timer);
      window[${JSON.stringify(fn)}] = old;
      try { old(...answer); } catch (e) {}
      resolve(answer.length > 1 ? answer : answer[0]);
    };
    chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)});
  })`, { timeout: 60000 });
  const openFeeds = async () => {
    page = await b.open(FEEDS);
    await until('the feeds page', async () => (await b.evaluate(page, 'typeof window.mastFeedsState')) === 'function', 15000);
    return until('the feeds', async () => { const s = await state(); return s && s.ready && s.state && (s.state.loaded || s.state.none) ? s : null; }, 15000, 100);
  };
  const shows = (what, fn, timeout = 15000) => until(what, async () => { const s = await state(); return fn(s) ? s : null; }, timeout, 100);
  const feedAt = (s, ending) => (s.state.feeds || []).find((f) => f.url.endsWith(ending));
  const feedById = (s, id) => (s.state.feeds || []).find((f) => f.id === id);
  const itemsOf = (s, id) => (s.state.items || []).filter((i) => i.feed === id);
  const titled = (s, title) => (s.state.items || []).find((i) => i.title === title);
  const quiet = (s) => s.state.checking === 0 && (s.state.feeds || []).every((f) => !f.busy);
  const add = (address) => ask('mastFeedAdded', 'feedsAdd', address);
  // Adds and waits until the page lists it.
  const follow = async (address) => {
    const answer = await add(address);
    if (answer.id) await shows(`the feed ${address}`, (s) => !!feedById(s, answer.id) && quiet(s));
    return answer;
  };
  const checkNow = async (id = '') => {
    await say('feedsCheck', id);
    await sleep(300);
    return shows('the check to end', quiet, 40000);
  };
  const view = async (kind, id = '') => { await b.evaluate(page, `window.mastFeedsShow(${JSON.stringify(kind)}, ${JSON.stringify(id)}); 0`); return state(); };
  const pwned = () => b.evaluate(page, 'String(window.pwned)');
  const webTabs = async () => (await b.pages()).filter((t) => t.url.startsWith('http'));
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-feeds-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };
  const k = {};   // ids kept between parts

  await r.part('Start', async () => {
    await b.launch();
    check('the browser starts and answers', true, b.version.Browser);
  });
  const done = (code) => {
    server.close();
    server.closeAllConnections();
    r.write(path.join(OUT, `${STAMP}-feeds-test.md`), `Feeds test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
      `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
      `- Test profile: \`${PROFILE}\``,
      `- Test site: \`${NEWS}\` (inside this script)`,
    ], [
      '## Not covered by this script',
      '',
      'Real feeds on the internet (only the made-up ones of this script), feeds in other encodings than UTF-8,',
      'hundreds of feeds at once (speed is not measured), the check every quarter of an hour while the page stays open',
      '(the test presses Check now), choosing a file for "Import a list" with the mouse (the test hands the text over),',
      'and the file "Export" saves (its text is checked).',
      '',
    ]);
    return code;
  };
  if (r.failed.length) return done(1);

  await r.part('Opens', async () => {
    const s = await openFeeds();
    check('the Feeds page opens and answers', s.state.loaded === true, JSON.stringify({ loaded: s.state.loaded, feeds: (s.state.feeds || []).length }));
    check('with no feeds, and nothing asked of any site', (s.state.feeds || []).length === 0 && (s.state.items || []).length === 0 && site.asked.length === 0, `${site.asked.length} requests`);
    const words = await b.evaluate(page, `document.getElementById('list').textContent`);
    check('and says how to start', /No feeds yet/.test(words), words.slice(0, 80));
  });
  if (r.failed.length) return done(1);

  if (wanted('adds')) await r.part('Adds', async () => {
    // Through the page's own line, as a person would.
    await b.evaluate(page, `document.getElementById('add').value = ${JSON.stringify(`${NEWS}/rss.xml`)}; document.getElementById('add-form').requestSubmit(); 0`);
    const s = await shows('the feed to be listed', (x) => !!feedAt(x, '/rss.xml') && quiet(x) && x.view.kind === 'feed');
    const feed = feedAt(s, '/rss.xml');
    k.rss = feed.id;
    check('an RSS feed is added by its address, with its own title', feed.title === 'Harbour News' && !feed.error, `"${feed.title}" ${feed.error}`);
    check('the page says so and shows the feed', /Following "Harbour News"|Following it/.test(s.note) && s.title === 'Harbour News', `${s.note} / ${s.title}`);
    check('the site it belongs to is the page link, not the feed link', feed.site === `${NEWS}/`, feed.site);
    const items = itemsOf(s, feed.id);
    check('its items are listed, all unread', items.length === 3 && feed.unread === 3 && items.every((i) => !i.read), `${items.length} items, ${feed.unread} unread`);
    check('newest first, by the dates the feed gives (RSS dates and dc:date)', items.map((i) => i.title).join(' | ') === 'First & foremost | Second & older | Just a note without a title.',
        items.map((i) => i.title).join(' | '));
    const first = items[0];
    check('markup in a description is read as plain text: tags out, entities read, spaces folded', first.summary === 'Hello bold world. Second paragraph here \u2014 done.', JSON.stringify(first.summary));
    check('a script in a description is dropped and nothing runs', !/pwned/.test(first.summary) && (await pwned()) === 'undefined', `window.pwned: ${await pwned()}`);
    check('a link that is not whole is made whole against the feed', items[1].link === `${NEWS}/a/2` && items[1].summary === 'The second body.', `${items[1].link} / ${items[1].summary}`);
    const noTitle = await b.evaluate(page, `(() => { const r = [...document.querySelectorAll('#list .it')].find((x) => x.querySelector('.name').textContent.startsWith('Just a note')); return r ? !r.querySelector('.sum') : null; })()`);
    check('its text is not shown a second time under it', noTitle === true, String(noTitle));
    check('an item with no title is named by its text, and one with no address cannot be opened', items[2].link === '' &&
        await b.evaluate(page, `[...document.querySelectorAll('#list .it')].find((r) => r.querySelector('.name').textContent.startsWith('Just a note')).querySelector('.name').disabled`),
        `link: "${items[2].link}"`);
    const again = await add(`${NEWS}/rss.xml`);
    const after = await state();
    check('adding the same feed again adds nothing', again.id === feed.id && after.state.feeds.length === 1, `${after.state.feeds.length} feeds`);
    try { await b.send('Target.activateTarget', { targetId: page }); await sleep(400); } catch { /* the picture is of what is in front */ }
    shots('one-feed');
  });

  if (wanted('atom')) await r.part('Atom', async () => {
    const answer = await follow(`${LOG}/atom.xml`);
    const s = await state();
    const feed = feedById(s, answer.id);
    k.atom = answer.id;
    check('an Atom feed is added, with its title', !!feed && feed.title === 'Deck Log', feed ? feed.title : answer.error);
    if (!feed) return;
    check('its site is the "alternate" link, not "self"', feed.site === `${LOG}/`, feed.site);
    const items = itemsOf(s, feed.id);
    check('entries are listed newest first (Atom dates, with and without an offset)', items.map((i) => i.title).join(' | ') === 'Newer entry | Older entry', items.map((i) => i.title).join(' | '));
    check('an entry links to its page, not to an attached file', items[1] && items[1].link === `${LOG}/a/older` && items[0].link === `${LOG}/a/newer`, items.map((i) => i.link).join(' | '));
    check('xhtml content becomes plain text, a bold word staying in its sentence', !!items[0] && items[0].summary === 'Written in xhtml. Two paragraphs.', JSON.stringify(items[0] && items[0].summary));
    const hours = items.map((i) => Math.round((Date.now() - i.date) / 3600000));
    check('the dates are the feed\'s own', hours[0] === 3 && hours[1] === 30, `${hours.join(' and ')} hours ago`);
  });

  if (wanted('finds')) await r.part('Finds', async () => {
    const answer = await follow(`${NEWS}/site/`);
    const s = await state();
    const feed = feedById(s, answer.id);
    k.found = answer.id;
    check('the address of a site finds the feed the site names', !!feed && feed.title === 'Found By Its Site', feed ? feed.title : answer.error);
    check('and what is followed is the feed, not the page', !!feed && feed.url === `${NEWS}/found.xml?a=1&b=2`, feed ? feed.url : '');
  });

  if (wanted('reads')) await r.part('Reads', async () => {
    if (!k.rss) return;
    let s = await view('unread');
    const total = s.rows.length;
    check('"Unread" lists what is unread, from every feed', total === (s.state.items || []).filter((i) => !i.read).length && total >= 3, `${total} rows`);
    const before = (await webTabs()).length;
    await b.evaluate(page, `[...document.querySelectorAll('#list .it .name')].find((n) => n.textContent === 'First & foremost').click(); 0`);
    const tab = await until('the article to open', async () => (await b.pages()).find((t) => t.url === `${NEWS}/a/1`), 15000, 150);
    check('opening an item opens the site in a new tab', !!tab && (await webTabs()).length === before + 1, tab ? tab.url : 'no tab');
    s = await shows('the item to be read', (x) => { const i = titled(x, 'First & foremost'); return i && i.read; });
    check('and marks it read', titled(s, 'First & foremost').read && feedById(s, k.rss).unread === 2, `${feedById(s, k.rss).unread} unread in the feed`);
    check('in "Unread" the row stays where it was, shown as read', s.rows.length === total && s.rows.find((x) => x.title === 'First & foremost').read, `${s.rows.length} rows, ${total} before`);
    s = await view('unread');
    check('opening "Unread" again leaves it out', s.rows.length === total - 1 && !s.rows.some((x) => x.title === 'First & foremost'), `${s.rows.length} rows`);
    await say('feedsRead', [titled(s, 'First & foremost').key], false);
    s = await shows('the item to be unread again', (x) => !titled(x, 'First & foremost').read);
    check('"Mark unread" makes it unread again', feedById(s, k.rss).unread === 3, `${feedById(s, k.rss).unread} unread`);
    await view('feed', k.rss);
    await b.evaluate(page, `document.getElementById('read-all').click(); 0`);
    s = await shows('the feed to be read', (x) => feedById(x, k.rss).unread === 0);
    const others = (s.state.feeds || []).filter((f) => f.id !== k.rss).reduce((n, f) => n + f.unread, 0);
    check('"Mark all read" on a feed reads that feed only', itemsOf(s, k.rss).every((i) => i.read) && (others > 0 || (s.state.feeds || []).length === 1), `${others} unread in the other feeds`);
    s = await view('all');
    check('"Everything" still lists what was read', s.rows.length === (s.state.items || []).length && s.rows.some((x) => x.read), `${s.rows.length} rows`);
    await b.evaluate(page, `document.getElementById('find').value = 'SECOND body'; document.getElementById('find').dispatchEvent(new Event('input')); 0`);
    s = await state();
    check('the find box looks in titles and text, whatever the capitals', s.rows.length === 1 && s.rows[0].title === 'Second & older', s.rows.map((x) => x.title).join(' | '));
    await view('unread');
    if (tab) await b.closeTab(tab.targetId);
  });

  if (wanted('news')) await r.part('News', async () => {
    const answer = await follow(`${NEWS}/changing.xml`);
    k.changing = answer.id;
    let s = await state();
    check('a feed with one item', !!answer.id && itemsOf(s, answer.id).length === 1, answer.error || `${itemsOf(s, answer.id).length} items`);
    if (!answer.id) return;
    await say('feedsReadAll', answer.id);
    await shows('it to be read', (x) => feedById(x, answer.id).unread === 0);
    const checkedBefore = feedById(await state(), answer.id).checked;
    await sleep(50);
    s = await checkNow(answer.id);
    const sent = site.asked.filter((a) => a.path === '/changing.xml');
    check('"Check now" asks the site, with what it said last time', sent.length === 2 && sent[1].etag === '"v1"', sent.map((a) => a.etag || 'no tag').join(' then '));
    check('a site that says "nothing new" changes nothing, and is not an error', site.answered304 === 1 && itemsOf(s, answer.id).length === 1 && !feedById(s, answer.id).error && feedById(s, answer.id).checked > checkedBefore,
        `${site.answered304} "nothing new" answers, error: "${feedById(s, answer.id).error}"`);
    site.version = 2;
    s = await checkNow(answer.id);
    const items = itemsOf(s, answer.id);
    check('a new item arrives unread, on top', items.length === 2 && items[0].title === 'Brand new' && !items[0].read, items.map((i) => `${i.title}${i.read ? ' (read)' : ''}`).join(' | '));
    check('and what was read stays read', items[1] && items[1].read && feedById(s, answer.id).unread === 1, `${feedById(s, answer.id).unread} unread`);
    site.status = 500;
    s = await checkNow(answer.id);
    check('a site in trouble keeps its items and says so', itemsOf(s, answer.id).length === 2 && /500/.test(feedById(s, answer.id).error), feedById(s, answer.id).error);
    site.status = 200;
    s = await checkNow(answer.id);
    check('and is fine again once the site is', !feedById(s, answer.id).error && itemsOf(s, answer.id).length === 2, feedById(s, answer.id).error || 'no error');
    // A cookie the site set in a tab (the article opened above) must not travel with a feed request.
    const jar = await b.evaluate(page, '0').then(() => site.asked.filter((a) => a.path.startsWith('/a/')).length);
    s = await checkNow('');
    const feedAsks = site.asked.filter((a) => /\.xml$/.test(a.path));
    check('no cookie is ever sent with a feed request', feedAsks.length >= 6 && feedAsks.every((a) => !a.cookie), `${feedAsks.length} feed requests, ${feedAsks.filter((a) => a.cookie).length} with a cookie (${jar} article pages set one)`);
    check('"Check now" with no feed chosen asks every feed', quiet(s) && (s.state.feeds || []).every((f) => f.checked > checkedBefore), `${(s.state.feeds || []).length} feeds`);
  });

  if (wanted('hostile')) await r.part('Hostile', async () => {
    const answer = await follow(`${NEWS}/hostile.xml`);
    const s = await state();
    const feed = feedById(s, answer.id);
    k.hostile = answer.id;
    check('a feed full of tags and odd links is still read', !!feed, answer.error || 'added');
    if (!feed) return;
    const items = itemsOf(s, feed.id);
    check('a tag in a feed\'s title is taken out, and a script with it', feed.title === 'Hostile feed' && feed.site === '', `"${feed.title}", site "${feed.site}"`);
    const tagged = items.find((i) => i.title === 'Tagged title');
    check('a tag in an item\'s title is taken out', !!tagged, items.map((i) => i.title).join(' | '));
    check('javascript:, file: and chrome: links are dropped', items.length === 3 && items.every((i) => i.link === ''), items.map((i) => i.link || 'none').join(' | '));
    check('markup that was escaped twice stays text', !!tagged && tagged.summary === 'click <b>kept as text</b>', tagged ? JSON.stringify(tagged.summary) : '');
    await view('feed', feed.id);
    const made = await b.evaluate(page, `document.querySelectorAll('#list script, #list iframe, #list img, #list a, #list b, #feeds script, #feeds img:not(.fav), #view-title *').length`);
    check('the page makes no element out of anything a feed sent, and nothing ran', made === 0 && (await pwned()) === 'undefined', `${made} elements, window.pwned: ${await pwned()}`);
    try { await b.send('Target.activateTarget', { targetId: page }); await sleep(400); } catch { /* the picture is of what is in front */ }
    shots('hostile');
    // A feed that names files to pull in: refused, or read without them. Either is safe.
    const pulls = await add(`${NEWS}/xxe.xml`);
    if (pulls.id) await shows('that feed', (x) => !!feedById(x, pulls.id) && quiet(x));
    const after = await state();
    const read = pulls.id ? itemsOf(after, pulls.id).map((i) => `${i.title}: ${i.summary}`).join(' | ') : '';
    check('a feed that points at other files reads none of them', !/TOP-SECRET|\[fonts\]|for 16-bit/i.test(read) && !site.asked.some((a) => a.path === '/secret'),
        `${pulls.id ? `read as: ${JSON.stringify(read)}` : `refused: ${pulls.error}`}; requests for the secret: ${site.asked.filter((a) => a.path === '/secret').length}`);
    if (pulls.id) { await say('feedsRemove', pulls.id); await shows('it to go', (x) => !feedById(x, pulls.id)); }
  });

  if (wanted('refuses')) await r.part('Refuses', async () => {
    const before = (await state()).state.feeds.length;
    let answer = await add(`${NEWS}/plain`);
    check('what is not a feed is not added, and the page says why', !answer.id && /No feed was found/.test(answer.error), answer.error);
    const s0 = await shows('the page to say so', (x) => /No feed was found/.test(x.note) && !x.adding);
    check('and the line is free for another try', !s0.adding);
    answer = await add(`${NEWS}/huge.xml`);
    check('a feed over 2 MB is refused', !answer.id && /too big/.test(answer.error), answer.error);
    for (const bad of ['ftp://news.localhost/feed.xml', 'chrome://settings/', 'file:///c:/windows/win.ini', 'javascript:alert(1)', 'data:text/xml,<rss/>', '   ']) {
      answer = await add(bad);
      check(`"${bad.trim() || 'spaces'}" is not a web address`, !answer.id && /not a web address/.test(answer.error), answer.error);
    }
    answer = await add('http://127.0.0.1:8499/feed.xml');
    check('an address where nothing answers says so', !answer.id && /Nothing answered/.test(answer.error), answer.error);
    // A blocked site is not asked, by its own address or by being sent on to it.
    await say('block', ['blocked.localhost'], '1h');
    await sleep(800);
    answer = await add(`${BLOCKED}/rss.xml`);
    check('the feed of a blocked site is refused', !answer.id && /blocked/.test(answer.error), answer.error);
    answer = await add(`${NEWS}/to-blocked.xml`);
    check('and so is one that sends on to a blocked site', !answer.id && /blocked/.test(answer.error), answer.error);
    check('the blocked site was never asked', !site.asked.some((a) => a.host === 'blocked.localhost'), `${site.asked.filter((a) => a.host === 'blocked.localhost').length} requests`);
    // Messages no page of ours sends.
    for (const [message, args] of [['feedsAdd', [42]], ['feedsAdd', []], ['feedsRemove', [{}]], ['feedsRename', ['nope', 'x']], ['feedsRead', ['x', true]], ['feedsRead', [[1, 2], 'yes']],
      ['feedsOpen', ['no-such-key']], ['feedsLater', [7]], ['feedsCheck', ['no-such-feed']], ['feedsReadAll', [null]], ['feedsImport', [12]]]) {
      await say(message, ...args);
    }
    await sleep(600);
    const s = await state();
    check('none of it added a feed, and odd messages change nothing', s.state.feeds.length === before, `${s.state.feeds.length} feeds, ${before} before`);
    check('and the browser is up', !!(await b.pages()).length);
    if (k.rss) {
      await say('feedsRename', k.rss, 'y'.repeat(5000));
      await sleep(600);
      check('a name of 5,000 letters is not taken', feedById(await state(), k.rss).title === 'Harbour News', feedById(await state(), k.rss).title.slice(0, 40));
      await say('feedsRename', k.rss, 'y'.repeat(1000));
      const long = await shows('the long name', (x) => /^y+$/.test(feedById(x, k.rss).title));
      check('and one of 1,000 is cut short', feedById(long, k.rss).title.length <= 300, `${feedById(long, k.rss).title.length} letters`);
      await say('feedsRename', k.rss, 'Harbour News');
      await shows('the name back', (x) => feedById(x, k.rss).title === 'Harbour News');
    }
  });

  if (wanted('imports')) await r.part('Imports', async () => {
    const before = (await state()).state.feeds.length;
    const list = `<?xml version="1.0"?><opml version="2.0"><head><title>From another reader</title></head><body>
      <outline text="News"><outline type="rss" text="Harbour again" xmlUrl="${NEWS}/rss.xml"/>
      <outline type="rss" text="Log, a second time" title="Log copy" xmlUrl="${LOG}/atom.xml?copy=1" htmlUrl="${LOG}/"/></outline>
      <outline text="No address"/><outline text="Odd" xmlUrl="javascript:alert(1)"/></body></opml>`;
    const count = await ask('mastFeedsImported', 'feedsImport', list);
    check('a list from another reader adds the feeds that are new', count === 1, `${count} added`);
    const s = await shows('the imported feed to be asked', (x) => x.state.feeds.length === before + 1 && quiet(x) && !!feedAt(x, 'copy=1') && feedAt(x, 'copy=1').count > 0, 40000);
    const feed = feedAt(s, 'copy=1');
    check('with what it published', feed.count === 2 && !feed.error, `${feed.count} items ${feed.error}`);
    k.copy = feed.id;
    const junk = await ask('mastFeedsImported', 'feedsImport', '<html><body>not a list</body></html>');
    const junk2 = await ask('mastFeedsImported', 'feedsImport', 'just words');
    check('what is not such a list is refused', junk === -1 && junk2 === -1, `${junk}, ${junk2}`);
    const out = await b.evaluate(page, `(() => { const text = window.mastFeedsOpml(); const doc = new DOMParser().parseFromString(text, 'text/xml');
      return { bad: !!doc.querySelector('parsererror'), urls: [...doc.querySelectorAll('outline')].map((o) => o.getAttribute('xmlUrl')) }; })()`);
    check('"Export" writes every feed as a list other readers take', !out.bad && out.urls.length === s.state.feeds.length && s.state.feeds.every((f) => out.urls.includes(f.url)), `${out.urls.length} of ${s.state.feeds.length}`);
  });

  if (wanted('names')) await r.part('Names', async () => {
    if (!k.atom) return;
    await say('feedsRename', k.atom, '  My   log  ');
    let s = await shows('the new name', (x) => feedById(x, k.atom).title === 'My log');
    check('a feed is renamed', feedById(s, k.atom).title === 'My log');
    s = await checkNow(k.atom);
    check('and keeps its name when the site is asked again', feedById(s, k.atom).title === 'My log' && !feedById(s, k.atom).error, feedById(s, k.atom).title);
    if (k.copy) {
      const had = (s.state.items || []).length;
      const own = itemsOf(s, k.copy).length;
      await view('feed', k.copy);
      await b.evaluate(page, `document.getElementById('remove').click(); 0`);
      s = await shows('the feed to go', (x) => !feedById(x, k.copy));
      check('"Stop following" takes the feed and its items away, and nothing else', (s.state.items || []).length === had - own && s.view.kind === 'unread', `${(s.state.items || []).length} items, ${had} before`);
    }
  });

  if (wanted('later')) await r.part('Later', async () => {
    if (!k.atom) return;
    const s = await state();
    const item = itemsOf(s, k.atom)[0];
    const answer = await ask('mastFeedLater', 'feedsLater', item.key);
    check('"Read later" puts an item on the reading list', Array.isArray(answer) && answer[0] === item.key && answer[1] === true, JSON.stringify(answer));
    const reading = await b.open('chrome://deck/reading');
    const listed = await until('the reading list', async () => {
      try { const st = await b.evaluate(reading, 'window.mastReadingState ? window.mastReadingState() : null'); return st && st.entries && st.entries.some((e) => e.url === item.link) ? st : null; } catch { return null; }
      // (the reading list's state: its handler's `entries`, each with `url` and `title`)
    }, 15000, 200).catch(() => null);
    check('and it is there, under its title', !!listed && listed.entries.find((e) => e.url === item.link).title === item.title, listed ? listed.entries.map((e) => e.title).join(' | ') : 'not on the list');
    await b.closeTab(reading);
    const none = s.state.items.find((i) => !i.link);
    if (none) {
      const no = await ask('mastFeedLater', 'feedsLater', none.key);
      check('one with no address cannot be', Array.isArray(no) && no[1] === false, JSON.stringify(no));
    }
  });

  if (wanted('goes')) await r.part('Goes', async () => {
    const before = (await b.pages()).filter((t) => t.url.startsWith(FEEDS)).length;
    await b.evaluate(page, `chrome.send('paletteRun', ['command', 'd:feeds']); 0`);
    const opened = await until('a second feeds page', async () => (await b.pages()).filter((t) => t.url.startsWith(FEEDS)).length > before, 10000, 150).catch(() => false);
    check('"Feeds" in the command palette opens this page', !!opened, `${(await b.pages()).filter((t) => t.url.startsWith(FEEDS)).length} feeds pages`);
    const other = (await b.pages()).find((t) => t.url.startsWith(FEEDS) && t.targetId !== page);
    if (other) {
      const same = await until('the second page to list the feeds', async () => {
        try { const st = await b.evaluate(other.targetId, 'window.mastFeedsState ? window.mastFeedsState() : null'); return st && st.ready && st.state.loaded ? st : null; } catch { return null; }
      }, 15000, 200).catch(() => null);
      const mine = await state();
      check('two Feeds pages show the same feeds', !!same && same.state.feeds.length === mine.state.feeds.length, same ? `${same.state.feeds.length} and ${mine.state.feeds.length}` : 'no answer');
      await b.closeTab(other.targetId);
    }
  });

  if (wanted('stays')) await r.part('Stays', async () => {
    const before = (await state()).state;
    await sleep(1200);   // the store writes a moment after a change
    await b.close();
    check('the feeds are in a file in the profile', existsSync(FILE), FILE);
    let kept = null;
    try { kept = JSON.parse(readFileSync(FILE, 'utf8')); } catch (e) { note(`the file: ${e.message}`); }
    check('which holds every feed', !!kept && kept.feeds.length === before.feeds.length, kept ? `${kept.feeds.length} feeds` : 'not readable');
    const asked = site.asked.length;
    await b.launch();
    const s = await openFeeds();
    const same = (a, c) => a.length === c.length && a.every((x) => c.some((y) => y.key === x.key && y.read === x.read && y.title === x.title && y.feed === x.feed));
    check('after a restart the feeds are there, with their names', s.state.feeds.length === before.feeds.length && before.feeds.every((f) => s.state.feeds.some((g) => g.id === f.id && g.title === f.title)),
        s.state.feeds.map((f) => f.title).join(' | '));
    check('and every item, read or unread as it was', same(before.items, s.state.items), `${s.state.items.length} items, ${before.items.length} before`);
    await sleep(1500);
    const now = site.asked.length - asked;
    check('feeds asked a moment ago are not asked again just because the page opened', now === 0, `${now} requests since the restart`);
  });

  r.section = 'End';
  if (!KEEP_OPEN) {
    try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
    // A crash while closing shows nowhere else: the window is gone either way.
    const left = b.crashFiles();
    check('nothing crashed, closing included: no crash file in the profile', left.length === 0, left.join(', ') || 'none');
    const came = b.extensions();
    check('no extension came into the profile by itself', came.length === 0, came.join(', ') || 'none');
  }
  return done(r.failed.length ? 1 : 0);
}

main().then((code) => process.exit(code), (e) => { console.error(e); process.exit(2); });
