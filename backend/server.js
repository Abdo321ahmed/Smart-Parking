require('dotenv').config();
const express = require('express');
const cors = require('cors');
const mysql = require('mysql2/promise');

const app = express();
app.use(cors());
app.use(express.json());

const pool = mysql.createPool({
  host: process.env.DB_HOST || 'localhost',
  user: process.env.DB_USER || 'root',
  password: process.env.DB_PASSWORD || '',
  database: process.env.DB_NAME || 'smart_parking',
  waitForConnections: true,
  connectionLimit: 10,
});

// ---------- helpers ----------
const wrap = (fn) => (req, res, next) => fn(req, res, next).catch(next);
const normUid = (u) => String(u || '').replace(/[^0-9a-f]/gi, '').toUpperCase();

// ESP32 authenticates with a shared key; the dashboard uses a bearer token.
const deviceAuth = (req, res, next) =>
  req.get('x-api-key') === process.env.DEVICE_API_KEY
    ? next()
    : res.status(401).json({ error: 'Invalid device key' });

const adminAuth = (req, res, next) =>
  req.get('authorization') === `Bearer ${process.env.ADMIN_TOKEN}`
    ? next()
    : res.status(401).json({ error: 'Unauthorized' });

// ---------- device endpoint (called by the ESP32) ----------
app.post('/api/access/check', deviceAuth, wrap(async (req, res) => {
  const uid = normUid(req.body.uid);
  if (!uid) return res.status(400).json({ error: 'uid is required' });

  const [rows] = await pool.query(
    `SELECT c.id AS card_id, c.is_active AS card_active,
            u.id AS user_id, u.name, u.is_active AS user_active
       FROM cards c JOIN users u ON u.id = c.user_id
      WHERE c.uid = ?`, [uid]);

  const row = rows[0];
  let allowed = false;
  let reason = 'unknown_card';
  if (row) {
    if (!row.card_active) reason = 'card_disabled';
    else if (!row.user_active) reason = 'user_disabled';
    else { allowed = true; reason = 'ok'; }
  }

  await pool.query(
    'INSERT INTO access_logs (card_uid, card_id, user_id, result, reason) VALUES (?,?,?,?,?)',
    [uid, row ? row.card_id : null, row ? row.user_id : null, allowed ? 'granted' : 'denied', reason]);

  res.json({ allowed, reason, name: row ? row.name : null });
}));

// ---------- dashboard: users ----------
app.get('/api/users', adminAuth, wrap(async (req, res) => {
  const [rows] = await pool.query('SELECT * FROM users ORDER BY id DESC');
  res.json(rows);
}));

app.post('/api/users', adminAuth, wrap(async (req, res) => {
  const { name, phone = null, plate_number = null } = req.body;
  if (!name) return res.status(400).json({ error: 'name is required' });
  const [r] = await pool.query(
    'INSERT INTO users (name, phone, plate_number) VALUES (?,?,?)', [name, phone, plate_number]);
  res.status(201).json({ id: r.insertId });
}));

app.put('/api/users/:id', adminAuth, wrap(async (req, res) => {
  const { name, phone, plate_number, is_active } = req.body;
  const [r] = await pool.query(
    `UPDATE users SET name = COALESCE(?, name), phone = COALESCE(?, phone),
            plate_number = COALESCE(?, plate_number), is_active = COALESCE(?, is_active)
      WHERE id = ?`, [name ?? null, phone ?? null, plate_number ?? null, is_active ?? null, req.params.id]);
  if (!r.affectedRows) return res.status(404).json({ error: 'User not found' });
  res.json({ ok: true });
}));

app.delete('/api/users/:id', adminAuth, wrap(async (req, res) => {
  const [r] = await pool.query('DELETE FROM users WHERE id = ?', [req.params.id]);
  if (!r.affectedRows) return res.status(404).json({ error: 'User not found' });
  res.json({ ok: true });
}));

// ---------- dashboard: cards ----------
app.get('/api/cards', adminAuth, wrap(async (req, res) => {
  const [rows] = await pool.query(
    `SELECT c.*, u.name AS user_name FROM cards c JOIN users u ON u.id = c.user_id ORDER BY c.id DESC`);
  res.json(rows);
}));

app.post('/api/cards', adminAuth, wrap(async (req, res) => {
  const uid = normUid(req.body.uid);
  const { user_id } = req.body;
  if (!uid || !user_id) return res.status(400).json({ error: 'uid and user_id are required' });
  const [r] = await pool.query('INSERT INTO cards (uid, user_id) VALUES (?,?)', [uid, user_id]);
  res.status(201).json({ id: r.insertId });
}));

app.put('/api/cards/:id', adminAuth, wrap(async (req, res) => {
  const { is_active, user_id } = req.body;
  const [r] = await pool.query(
    'UPDATE cards SET is_active = COALESCE(?, is_active), user_id = COALESCE(?, user_id) WHERE id = ?',
    [is_active ?? null, user_id ?? null, req.params.id]);
  if (!r.affectedRows) return res.status(404).json({ error: 'Card not found' });
  res.json({ ok: true });
}));

app.delete('/api/cards/:id', adminAuth, wrap(async (req, res) => {
  const [r] = await pool.query('DELETE FROM cards WHERE id = ?', [req.params.id]);
  if (!r.affectedRows) return res.status(404).json({ error: 'Card not found' });
  res.json({ ok: true });
}));

// ---------- dashboard: access records ----------
// GET /api/logs?result=denied&limit=50&offset=0
// To enroll a new card: scan it (it gets logged as "unknown_card"), then register that UID from the dashboard.
app.get('/api/logs', adminAuth, wrap(async (req, res) => {
  const limit = Math.min(parseInt(req.query.limit, 10) || 50, 500);
  const offset = parseInt(req.query.offset, 10) || 0;
  const params = [];
  let where = '';
  if (['granted', 'denied'].includes(req.query.result)) {
    where = 'WHERE l.result = ?';
    params.push(req.query.result);
  }
  const [rows] = await pool.query(
    `SELECT l.id, l.card_uid, l.result, l.reason, l.created_at, u.name AS user_name
       FROM access_logs l LEFT JOIN users u ON u.id = l.user_id
       ${where} ORDER BY l.id DESC LIMIT ? OFFSET ?`, [...params, limit, offset]);
  res.json(rows);
}));

// ---------- errors ----------
app.use((err, req, res, next) => {
  if (err.code === 'ER_DUP_ENTRY') return res.status(409).json({ error: 'Already exists' });
  if (err.code === 'ER_NO_REFERENCED_ROW_2') return res.status(400).json({ error: 'user_id does not exist' });
  console.error(err);
  res.status(500).json({ error: 'Server error' });
});

const port = process.env.PORT || 3000;
app.listen(port, () => console.log(`Smart Parking API running on port ${port}`));
