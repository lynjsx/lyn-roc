ALTER TABLE tasks ADD COLUMN labels TEXT NOT NULL DEFAULT '';
CREATE TABLE checks (id INTEGER PRIMARY KEY, task_id INTEGER NOT NULL REFERENCES tasks(id), text TEXT NOT NULL, done INTEGER NOT NULL DEFAULT 0);
CREATE INDEX checks_of_a_task ON checks (task_id);
-- The files are in storage/, under a name that nobody can guess; "name" is what the visitor called them.
CREATE TABLE files (id INTEGER PRIMARY KEY, task_id INTEGER NOT NULL REFERENCES tasks(id), user_id INTEGER NOT NULL REFERENCES users(id), name TEXT NOT NULL, path TEXT NOT NULL, size INTEGER NOT NULL, at TEXT NOT NULL DEFAULT (datetime('now')));
CREATE INDEX files_of_a_task ON files (task_id);
CREATE TABLE activity (id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id), user_id INTEGER REFERENCES users(id), what TEXT NOT NULL, at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now')));
CREATE INDEX activity_of_a_project ON activity (project_id, id);
CREATE TABLE digests (id INTEGER PRIMARY KEY, email TEXT NOT NULL, body TEXT NOT NULL, at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now')));

UPDATE tasks SET labels = 'mouse, touch' WHERE code = 'SFL-105';
UPDATE tasks SET labels = 'mail' WHERE code = 'SFL-104';
INSERT INTO checks (task_id, text, done) VALUES (5, 'Between columns', 1), (5, 'Inside a column', 1), (5, 'On a phone', 0);
INSERT INTO activity (project_id, user_id, what) VALUES (1, 4, 'moved SFL-105 to In progress'), (1, 1, 'started Sprint 7');
-- down
DROP TABLE digests; DROP TABLE activity; DROP TABLE files; DROP TABLE checks; ALTER TABLE tasks DROP COLUMN labels;
