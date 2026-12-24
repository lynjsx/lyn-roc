CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE NOCASE, email TEXT NOT NULL UNIQUE, role TEXT NOT NULL DEFAULT 'writer', password_hash TEXT NOT NULL DEFAULT '', joined TEXT NOT NULL DEFAULT (date('now')));
CREATE TABLE categories (id INTEGER PRIMARY KEY, slug TEXT NOT NULL UNIQUE, name TEXT NOT NULL, color TEXT NOT NULL);
CREATE TABLE threads (id INTEGER PRIMARY KEY, category_id INTEGER NOT NULL REFERENCES categories(id), user_id INTEGER NOT NULL REFERENCES users(id), title TEXT NOT NULL, locked INTEGER NOT NULL DEFAULT 0, solution_id INTEGER);
CREATE TABLE posts (
  id INTEGER PRIMARY KEY, thread_id INTEGER NOT NULL REFERENCES threads(id), user_id INTEGER NOT NULL REFERENCES users(id), body TEXT NOT NULL,
  hidden INTEGER NOT NULL DEFAULT 0, edited INTEGER NOT NULL DEFAULT 0, at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now'))
);
CREATE INDEX posts_of_a_thread ON posts (thread_id);
CREATE TABLE votes (post_id INTEGER NOT NULL REFERENCES posts(id), user_id INTEGER NOT NULL REFERENCES users(id), PRIMARY KEY (post_id, user_id));

INSERT INTO users (id, name, email, role) VALUES (1, 'Maya', 'maya@forum.example', 'moderator'), (2, 'Kenji', 'kenji@forum.example', 'writer'), (3, 'Ada', 'ada@forum.example', 'writer'), (4, 'Leo', 'leo@forum.example', 'writer');
INSERT INTO categories VALUES (1, 'help', 'Help', '#0ea5e9'), (2, 'garden', 'Garden', '#16a34a'), (3, 'talk', 'Talk', '#a855f7');
INSERT INTO threads (id, category_id, user_id, title, locked, solution_id) VALUES
  (1, 3, 1, 'Welcome: how we talk here', 1, NULL), (2, 1, 2, 'My bicycle bell rings by itself', 0, 4), (3, 2, 3, 'What grows on a dark balcony?', 0, NULL), (4, 3, 4, '100% wool or not?', 0, NULL);
INSERT INTO posts (id, thread_id, user_id, body, hidden) VALUES
  (1, 1, 1, 'Be kind, stay on the subject, and say so when an answer helped you.', 0), (2, 2, 2, 'On each cobblestone it rings. What can I do?', 0), (3, 2, 4, 'Buy cheap bells at my shop!!!', 1),
  (4, 2, 3, 'The spring inside is loose. Bend it a little:' || char(10) || '1. Take off the lid' || char(10) || '2. Press the spring flat', 0), (5, 3, 3, 'It has two hours of sun, at most.', 0),
  (6, 3, 1, 'Ferns, mint and ivy do well for me.', 0), (7, 4, 4, 'Is a jumper of <50% wool still warm?', 0);
INSERT INTO votes VALUES (4, 1), (4, 2), (6, 3);
-- down
DROP TABLE votes; DROP TABLE posts; DROP TABLE threads; DROP TABLE categories; DROP TABLE users;
