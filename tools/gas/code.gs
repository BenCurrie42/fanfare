/**
 * Fanfare feedback collector — Google Apps Script Web App.
 * =========================================================
 * Receives two message types from the Fanfare desktop app and appends them
 * to this spreadsheet:
 *   type "template_request"  -> tab "Requests"   (maker/model the user wants
 *                                 added to the controller-template library)
 *   type "feature_request"   -> tab "Features"   (feature-request box, About
 *                                 screen)
 *
 * Expected JSON POST body:
 *   { type: "template_request"|"feature_request",
 *     appVersion: "1.8.4", maker: "Roland", model: "RD-88",
 *     note: "...", clientGuid: "<random app-generated id>",
 *     sig: "<SHARED_SECRET below>", hp: "" }   // hp = honeypot, must be empty
 *
 * Response: {"ok":true} or {"ok":false,"error":"..."} as JSON.
 *
 * SETUP (one time, ~5 minutes):
 *  1. Create a new Google Sheet, e.g. "Fanfare Feedback".
 *  2. Extensions -> Apps Script. Delete the stub, paste this whole file.
 *  3. Set SHARED_SECRET below to a long random string. It is baked into the
 *     app binary (so it is NOT truly secret once shipped) — it only filters
 *     lazy scripts. Never commit it to the fanfare repo.
 *  3b. Set NOTIFY_EMAIL below to where per-submission alerts should go.
 *     MailApp adds an "send email as you" scope: after pasting, Run any
 *     function once in the editor and re-complete the OAuth consent, then
 *     redeploy. Consumer-account email quota is ~100/day; this script caps
 *     itself at MAX_NOTIFY_PER_DAY (20) as a mail-bomb guard.
 *  4. Save, then Deploy -> New deployment -> gear icon -> "Web app".
 *     - Execute as: Me
 *     - Who has access: Anyone
 *     Deploy, authorize, and copy the Web app URL (ends in /exec).
 *  5. IMPORTANT: to change the script later, use Deploy -> Manage
 *     deployments -> Edit (pencil) -> Version: New version. Creating a NEW
 *     deployment would change the /exec URL and break every shipped app.
 *  6. Send the /exec URL back so it lands in docs/feedback-endpoint.json
 *     (served via GitHub Pages) — the app resolves the endpoint there so it
 *     can be rotated or disabled without shipping a new binary.
 *
 * Optional self-test: select `selfTest` below and press Run once after
 * setup; a row should appear on the "Requests" tab.
 */

// === CONFIG ================================================================
const SHARED_SECRET = 'CHANGE_ME_set_a_long_random_string';
const NOTIFY_EMAIL = 'CHANGE_ME_set_your_email';   // per-submission notification
const MAX_NOTIFY_PER_DAY = 20;   // mail-bomb guard: sheet always records,
                                 // only the EMAILS are capped
const MAX_NOTE_LEN = 1000;
const MAX_FIELD_LEN = 120;
const MAX_PER_GUID_PER_HOUR = 5;
const RATE_WINDOW_SEC = 3600;
const DEDUPE_WINDOW_SEC = 86400; // identical submission within 24h -> drop
// ==========================================================================

const TABS = {
  template_request: 'Requests',
  feature_request: 'Features'
};

function doPost(e) {
  const lock = LockService.getScriptLock();
  try {
    lock.waitLock(10000);

    if (!e || !e.postData || !e.postData.contents)
      return json_({ ok: false, error: 'body' }, 400);
    let body;
    try {
      body = JSON.parse(e.postData.contents);
    } catch (_) {
      return json_({ ok: false, error: 'json' }, 400);
    }

    // Honeypot: accept-and-drop so bots think they succeeded.
    if (String(body.hp || '').length > 0) return json_({ ok: true });

    if (String(body.sig || '') !== SHARED_SECRET)
      return json_({ ok: false, error: 'auth' }, 403);

    const type = String(body.type || '');
    const tab = TABS[type];
    if (!tab) return json_({ ok: false, error: 'type' }, 400);

    const guid = clip_(body.clientGuid, 64);
    const appVersion = clip_(body.appVersion, 24);
    const maker = clip_(body.maker, MAX_FIELD_LEN);
    const model = clip_(body.model, MAX_FIELD_LEN);
    const note = clip_(body.note, MAX_NOTE_LEN);

    // Rate limit per client GUID (GAS web apps do not expose caller IP).
    const cache = CacheService.getScriptCache();
    const rlKey = 'rl:' + guid;
    const hits = Number(cache.get(rlKey) || 0);
    if (hits >= MAX_PER_GUID_PER_HOUR)
      return json_({ ok: false, error: 'rate' }, 429);
    cache.put(rlKey, String(hits + 1), RATE_WINDOW_SEC);

    // Dedupe identical content from the same GUID within the window.
    const fp = Utilities.base64Encode(Utilities.computeDigest(
        Utilities.DigestAlgorithm.MD5, guid + '|' + type + '|' + maker + '|' +
        model + '|' + note, Utilities.Charset.UTF_8));
    if (cache.get('dupe:' + fp)) return json_({ ok: true, dupe: true });
    cache.put('dupe:' + fp, '1', DEDUPE_WINDOW_SEC);

    const ss = SpreadsheetApp.getActiveSpreadsheet();
    const sheet = ss.getSheetByName(tab) || ss.insertSheet(tab);
    sheet.appendRow([new Date().toISOString(), type, appVersion, maker, model,
                     note, guid]);
    notify_(type, appVersion, maker, model, note, guid);
    return json_({ ok: true });
  } catch (err) {
    return json_({ ok: false, error: 'server' }, 500);
  } finally {
    try { lock.releaseLock(); } catch (_) {}
  }
}

// Health ping — the app (and you, in a browser) can verify the deployment
// is alive. Returns no data.
function doGet() {
  return json_({ ok: true, service: 'fanfare-feedback' });
}

function clip_(v, n) {
  return String(v == null ? '' : v).slice(0, n);
}

// Email notification per ACCEPTED submission. Auth failures, honeypot drops,
// rate-limited and deduped submissions never reach here, so attackers who
// extract the secret cannot flood the inbox beyond MAX_NOTIFY_PER_DAY/day.
// Email failure must never fail the submission itself -> log and continue.
function notify_(type, appVersion, maker, model, note, guid) {
  try {
    const cache = CacheService.getScriptCache();
    const dayKey = 'notify:' + Utilities.formatDate(new Date(), 'UTC', 'yyyyMMdd');
    const sent = Number(cache.get(dayKey) || 0);
    if (sent >= MAX_NOTIFY_PER_DAY) return;
    cache.put(dayKey, String(sent + 1), 86400);
    const label = (type === 'feature_request') ? 'feature request'
                                               : 'controller suggestion';
    const subject = 'Fanfare ' + label +
        (maker ? ': ' + maker + (model ? ' ' + model : '') : '');
    const textBody =
        'Type:  ' + type + '\n' +
        'App:   ' + (appVersion || '?') + '\n' +
        'Maker: ' + (maker || '-') + '\n' +
        'Model: ' + (model || '-') + '\n' +
        'Note:  ' + (note || '(none)') + '\n' +
        'GUID:  ' + (guid || '-') +
        (sent + 1 >= MAX_NOTIFY_PER_DAY
            ? '\n\n(daily notification cap reached; further submissions today '
              + 'are in the spreadsheet but will not email)'
            : '');
    Logger.log('notify_: subject="' + subject + '", body length ' +
               textBody.length);
    MailApp.sendEmail({
      to: NOTIFY_EMAIL,
      subject: subject,
      body: textBody
    });
  } catch (e) {
    Logger.log('notify_ failed: ' + e);
  }
}

function json_(obj, code) {
  return ContentService.createTextOutput(JSON.stringify(obj))
      .setMimeType(ContentService.MimeType.JSON);
}

// Editor-only self-test: Run this once from the Apps Script editor after
// deploying; check the "Requests" tab for a row.
function selfTest() {
  const body = {
    postData: { contents: JSON.stringify({
      type: 'template_request', appVersion: 'test', maker: 'Test Maker',
      model: 'Test Model 61', note: 'self-test row — safe to delete',
      clientGuid: 'selftest', sig: SHARED_SECRET, hp: ''
    }) }
  };
  const res = doPost(body);
  Logger.log(res.getContent());
}
