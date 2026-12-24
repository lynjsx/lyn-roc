CREATE TABLE users (
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, email TEXT NOT NULL UNIQUE, role TEXT NOT NULL DEFAULT 'member',
  title TEXT NOT NULL DEFAULT '', color TEXT NOT NULL DEFAULT '#6366f1', capacity INTEGER NOT NULL DEFAULT 20, password_hash TEXT NOT NULL DEFAULT ''
);
CREATE TABLE projects (id INTEGER PRIMARY KEY, code TEXT NOT NULL UNIQUE, name TEXT NOT NULL, color TEXT NOT NULL, next_number INTEGER NOT NULL DEFAULT 101);
CREATE TABLE columns (
  id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id), name TEXT NOT NULL, color TEXT NOT NULL,
  wip INTEGER NOT NULL DEFAULT 0, position INTEGER NOT NULL, is_done INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE sprints (
  id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id), name TEXT NOT NULL, goal TEXT NOT NULL DEFAULT '',
  starts TEXT NOT NULL, ends TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'planned'
);
CREATE TABLE tasks (
  id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id), column_id INTEGER NOT NULL REFERENCES columns(id),
  sprint_id INTEGER REFERENCES sprints(id), code TEXT NOT NULL UNIQUE, title TEXT NOT NULL, about TEXT NOT NULL DEFAULT '',
  priority TEXT NOT NULL DEFAULT 'medium', kind TEXT NOT NULL DEFAULT 'feature', points INTEGER NOT NULL DEFAULT 3,
  assignee_id INTEGER REFERENCES users(id), due TEXT NOT NULL DEFAULT '', position INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX tasks_of_a_column ON tasks (project_id, column_id, position);
CREATE TABLE comments (id INTEGER PRIMARY KEY, task_id INTEGER NOT NULL REFERENCES tasks(id), user_id INTEGER NOT NULL REFERENCES users(id), body TEXT NOT NULL, at TEXT NOT NULL DEFAULT (datetime('now')));

INSERT INTO users (id, name, email, role, title, color, capacity) VALUES
  (1, 'Maya Lin', 'maya@kanban.example', 'admin', 'Head of engineering', '#6366f1', 18),
  (2, 'Jordan Cruz', 'jordan@kanban.example', 'lead', 'Backend', '#0ea5e9', 24),
  (3, 'Aisha Patel', 'aisha@kanban.example', 'lead', 'Design', '#ec4899', 20),
  (4, 'Lucas Meyer', 'lucas@kanban.example', 'member', 'Full stack', '#10b981', 22),
  (5, 'Nadia Kim', 'nadia@kanban.example', 'member', 'Operations', '#f59e0b', 20),
  (6, 'Rafael Silva', 'rafael@kanban.example', 'guest', 'Watches only', '#8b5cf6', 0);
INSERT INTO projects (id, code, name, color, next_number) VALUES (1, 'SFL', 'SprintFlow', '#6366f1', 109), (2, 'MOB', 'Mobile app', '#ec4899', 203);
INSERT INTO columns (id, project_id, name, color, wip, position, is_done) VALUES
  (1, 1, 'Backlog', '#64748b', 0, 1, 0), (2, 1, 'Ready', '#3b82f6', 5, 2, 0), (3, 1, 'In progress', '#f59e0b', 3, 3, 0), (4, 1, 'Review', '#8b5cf6', 3, 4, 0), (5, 1, 'Done', '#10b981', 0, 5, 1),
  (6, 2, 'To do', '#3b82f6', 0, 1, 0), (7, 2, 'Doing', '#f59e0b', 2, 2, 0), (8, 2, 'Done', '#10b981', 0, 3, 1);
INSERT INTO sprints (id, project_id, name, goal, starts, ends, status) VALUES
  (1, 1, 'Sprint 7', 'Boards that a team can use', date('now', '-4 days'), date('now', '+10 days'), 'active'),
  (2, 1, 'Sprint 8', 'Reports', date('now', '+11 days'), date('now', '+25 days'), 'planned');
INSERT INTO tasks (project_id, column_id, sprint_id, code, title, about, priority, kind, points, assignee_id, due, position) VALUES
  (1, 1, NULL, 'SFL-101', 'Colours for columns', 'A lead chooses them, with a limit for each column.', 'medium', 'feature', 5, NULL, date('now', '+10 days'), 1),
  (1, 1, 2, 'SFL-102', 'A list of keyboard shortcuts', 'Shown with the key ?', 'low', 'chore', 2, NULL, date('now', '+12 days'), 2),
  (1, 2, 1, 'SFL-103', 'Double clicks on a filter', 'The second click shouldn''t count.', 'urgent', 'bug', 3, 3, date('now', '+1 days'), 1),
  (1, 2, 1, 'SFL-104', 'Overdue tasks by mail', 'Each morning, to the leads.', 'medium', 'chore', 3, NULL, date('now', '+4 days'), 2),
  (1, 3, 1, 'SFL-105', 'Drag cards between columns', 'With a line where the card would go.', 'urgent', 'feature', 8, 4, date('now', '+1 days'), 1),
  (1, 3, 1, 'SFL-106', 'Two people move one card', 'What the server says counts.', 'high', 'bug', 5, 2, date('now', '-1 days'), 2),
  (1, 4, 1, 'SFL-107', 'Tasks as CSV', '', 'medium', 'feature', 3, 5, date('now', '+3 days'), 1),
  (1, 5, 1, 'SFL-108', 'Comments', '', 'medium', 'feature', 5, 4, date('now', '-9 days'), 1),
  (2, 6, NULL, 'MOB-201', 'Buttons instead of dragging', 'On a phone.', 'high', 'feature', 3, 3, date('now', '+4 days'), 1),
  (2, 7, NULL, 'MOB-202', 'Say when there is no connection', '', 'medium', 'bug', 2, 4, '', 1);
INSERT INTO comments (task_id, user_id, body) VALUES (5, 1, 'Works well with the mouse. What about the keyboard?'), (5, 4, 'There are arrows on each card.');
-- down
DROP TABLE comments; DROP TABLE tasks; DROP TABLE sprints; DROP TABLE columns; DROP TABLE projects; DROP TABLE users;
