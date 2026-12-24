ALTER TABLE users ADD COLUMN skills TEXT NOT NULL DEFAULT '';
ALTER TABLE users ADD COLUMN active INTEGER NOT NULL DEFAULT 1;
ALTER TABLE departments ADD COLUMN budget INTEGER NOT NULL DEFAULT 0;
ALTER TABLE leave ADD COLUMN kind TEXT NOT NULL DEFAULT 'holiday';
-- asked, agreed (by the colleague), done (by a manager); or refused
CREATE TABLE swaps (
  id INTEGER PRIMARY KEY, shift_id INTEGER NOT NULL REFERENCES shifts(id) ON DELETE CASCADE, from_id INTEGER NOT NULL REFERENCES users(id), to_id INTEGER NOT NULL REFERENCES users(id), reason TEXT NOT NULL DEFAULT '',
  status TEXT NOT NULL DEFAULT 'asked' CHECK (status IN ('asked', 'agreed', 'done', 'refused')), decided_by INTEGER REFERENCES users(id)
);
CREATE UNIQUE INDEX one_open_swap ON swaps (shift_id) WHERE status IN ('asked', 'agreed');
CREATE TABLE log (id INTEGER PRIMARY KEY, user_id INTEGER REFERENCES users(id), what TEXT NOT NULL, at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now')));

UPDATE departments SET budget = 420000 WHERE id = 1;
UPDATE departments SET budget = 90000 WHERE id = 2;
UPDATE users SET skills = 'Grill, bread' WHERE id = 2;
UPDATE users SET skills = 'Pastry' WHERE id = 3;
UPDATE users SET skills = 'Coffee, till' WHERE id IN (4, 5);
INSERT INTO users (id, department_id, name, email, role, title, wage_cents, max_hours) VALUES (6, 1, 'Nora Adler', 'nora@roster.example', 'manager', 'Stands in for Maya', 3000, 30);
-- down
DROP TABLE log; DROP TABLE swaps; DELETE FROM users WHERE id = 6; ALTER TABLE leave DROP COLUMN kind; ALTER TABLE departments DROP COLUMN budget; ALTER TABLE users DROP COLUMN active; ALTER TABLE users DROP COLUMN skills;
