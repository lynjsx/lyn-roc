ALTER TABLE users ADD COLUMN bio TEXT NOT NULL DEFAULT '';
ALTER TABLE users ADD COLUMN suspended_until TEXT;
ALTER TABLE threads ADD COLUMN pinned INTEGER NOT NULL DEFAULT 0;
CREATE TABLE tags (thread_id INTEGER NOT NULL REFERENCES threads(id), tag TEXT NOT NULL, PRIMARY KEY (thread_id, tag));
CREATE INDEX threads_of_a_tag ON tags (tag);
CREATE TABLE polls (id INTEGER PRIMARY KEY, thread_id INTEGER NOT NULL UNIQUE REFERENCES threads(id), question TEXT NOT NULL);
CREATE TABLE poll_options (id INTEGER PRIMARY KEY, poll_id INTEGER NOT NULL REFERENCES polls(id), text TEXT NOT NULL);
CREATE TABLE poll_votes (poll_id INTEGER NOT NULL REFERENCES polls(id), user_id INTEGER NOT NULL REFERENCES users(id), option_id INTEGER NOT NULL REFERENCES poll_options(id), PRIMARY KEY (poll_id, user_id));
CREATE TABLE bookmarks (user_id INTEGER NOT NULL REFERENCES users(id), thread_id INTEGER NOT NULL REFERENCES threads(id), PRIMARY KEY (user_id, thread_id));
-- reply, mention, solution, message
CREATE TABLE notices (id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL REFERENCES users(id), by_id INTEGER NOT NULL REFERENCES users(id), kind TEXT NOT NULL, thread_id INTEGER REFERENCES threads(id), seen INTEGER NOT NULL DEFAULT 0, at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now')));
CREATE INDEX notices_of_a_user ON notices (user_id, seen);
CREATE TABLE messages (id INTEGER PRIMARY KEY, from_id INTEGER NOT NULL REFERENCES users(id), to_id INTEGER NOT NULL REFERENCES users(id), body TEXT NOT NULL, at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now')));
CREATE INDEX messages_between ON messages (from_id, to_id);
CREATE TABLE reports (id INTEGER PRIMARY KEY, post_id INTEGER NOT NULL REFERENCES posts(id), user_id INTEGER NOT NULL REFERENCES users(id), reason TEXT NOT NULL, decided_by INTEGER REFERENCES users(id), at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now')), UNIQUE (post_id, user_id));
-- What stood in a post before somebody changed it
CREATE TABLE revisions (id INTEGER PRIMARY KEY, post_id INTEGER NOT NULL REFERENCES posts(id), body TEXT NOT NULL, at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now')));

UPDATE threads SET pinned = 1 WHERE id = 1;
UPDATE users SET bio = 'Ferns, bicycles, and this forum' WHERE id = 1;
INSERT INTO tags VALUES (2, 'bicycle'), (2, 'noise'), (3, 'balcony'), (3, 'shade'), (4, 'wool');
INSERT INTO polls (id, thread_id, question) VALUES (1, 4, 'How much wool is in your jumper?');
INSERT INTO poll_options (id, poll_id, text) VALUES (1, 1, 'All of it'), (2, 1, 'Half'), (3, 1, 'None');
INSERT INTO poll_votes VALUES (1, 1, 2), (1, 2, 1);
INSERT INTO messages (from_id, to_id, body) VALUES (3, 2, 'Did the spring hold?');
INSERT INTO reports (post_id, user_id, reason) VALUES (7, 2, 'Belongs to the garden');
-- down
DROP TABLE revisions; DROP TABLE reports; DROP TABLE messages; DROP TABLE notices; DROP TABLE bookmarks; DROP TABLE poll_votes; DROP TABLE poll_options; DROP TABLE polls; DROP TABLE tags; ALTER TABLE threads DROP COLUMN pinned; ALTER TABLE users DROP COLUMN suspended_until; ALTER TABLE users DROP COLUMN bio;
