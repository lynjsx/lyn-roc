CREATE TABLE departments (id INTEGER PRIMARY KEY, name TEXT NOT NULL, color TEXT NOT NULL, people INTEGER NOT NULL DEFAULT 1);
CREATE TABLE users (
  id INTEGER PRIMARY KEY, department_id INTEGER NOT NULL REFERENCES departments(id), name TEXT NOT NULL, email TEXT NOT NULL UNIQUE, role TEXT NOT NULL DEFAULT 'staff',
  title TEXT NOT NULL DEFAULT '', wage_cents INTEGER NOT NULL DEFAULT 0, max_hours INTEGER NOT NULL DEFAULT 40, password_hash TEXT NOT NULL DEFAULT ''
);
CREATE TABLE shifts (
  id INTEGER PRIMARY KEY, user_id INTEGER REFERENCES users(id), department_id INTEGER NOT NULL REFERENCES departments(id), day TEXT NOT NULL,
  starts TEXT NOT NULL, ends TEXT NOT NULL, rest INTEGER NOT NULL DEFAULT 30, published INTEGER NOT NULL DEFAULT 0, notes TEXT NOT NULL DEFAULT ''
);
CREATE INDEX shifts_of_a_day ON shifts (day, user_id);
CREATE TABLE leave (
  id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL REFERENCES users(id), first TEXT NOT NULL, last TEXT NOT NULL, reason TEXT NOT NULL DEFAULT '',
  status TEXT NOT NULL DEFAULT 'asked', decided_by INTEGER REFERENCES users(id)
);

INSERT INTO departments VALUES (1, 'Kitchen', '#f59e0b', 2), (2, 'Counter', '#0ea5e9', 1);
INSERT INTO users (id, department_id, name, email, role, title, wage_cents, max_hours) VALUES
  (1, 1, 'Maya Lin', 'maya@roster.example', 'manager', 'Runs the café', 3400, 40),
  (2, 1, 'Tom Berg', 'tom@roster.example', 'staff', 'Cook', 2600, 40),
  (3, 1, 'Ines Costa', 'ines@roster.example', 'staff', 'Cook', 2500, 24),
  (4, 2, 'Sam Okoye', 'sam@roster.example', 'staff', 'Barista', 2200, 32),
  (5, 2, 'Lea Novak', 'lea@roster.example', 'staff', 'Barista', 2150, 20);
WITH RECURSIVE d(n, day) AS (SELECT 0, date('now', 'weekday 0', '-6 days') UNION ALL SELECT n + 1, date(day, '+1 day') FROM d WHERE n < 4)
INSERT INTO shifts (user_id, department_id, day, starts, ends, published)
  SELECT 2, 1, day, '07:00', '15:00', 1 FROM d UNION ALL SELECT 4, 2, day, '08:00', '14:00', 1 FROM d WHERE n < 4
  UNION ALL SELECT 3, 1, day, '14:00', '22:00', 0 FROM d WHERE n IN (1, 3) UNION ALL SELECT NULL, 2, day, '14:00', '20:00', 1 FROM d WHERE n IN (2, 4);
INSERT INTO leave (user_id, first, last, reason, status) VALUES (5, date('now', 'weekday 0', '-6 days'), date('now', 'weekday 0', '-4 days'), 'A wedding', 'granted'), (3, date('now', '+20 days'), date('now', '+27 days'), 'Holiday', 'asked');
-- down
DROP TABLE leave; DROP TABLE shifts; DROP TABLE users; DROP TABLE departments;
