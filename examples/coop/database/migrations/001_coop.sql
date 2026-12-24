CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL, email TEXT NOT NULL UNIQUE, points INTEGER NOT NULL DEFAULT 0, role TEXT NOT NULL DEFAULT 'pending', password_hash TEXT NOT NULL DEFAULT '', joined TEXT NOT NULL DEFAULT (date('now')));
-- Each movement of money, in cents. A balance is a sum of these; it stands nowhere else.
CREATE TABLE moves (
  id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL REFERENCES users(id), account TEXT NOT NULL CHECK (account IN ('savings', 'shares', 'term', 'loan')), cents INTEGER NOT NULL CHECK (cents <> 0),
  note TEXT NOT NULL DEFAULT '', loan_id INTEGER REFERENCES loans(id), by_id INTEGER NOT NULL REFERENCES users(id), at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now'))
);
CREATE INDEX moves_of_a_member ON moves (user_id, account);
-- What the coop lends, and on which terms. Rates and fees in percent; a flat rate is on the whole sum for the whole time.
CREATE TABLE loan_products (
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, about TEXT NOT NULL, rate REAL NOT NULL, flat INTEGER NOT NULL, fee REAL NOT NULL, least INTEGER NOT NULL, most INTEGER NOT NULL,
  months_from INTEGER NOT NULL, months_to INTEGER NOT NULL, comakers INTEGER NOT NULL, board_above INTEGER NOT NULL, for_goods INTEGER NOT NULL DEFAULT 0
);
-- comakers, asked, board, granted, paid; or refused
CREATE TABLE loans (
  id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL REFERENCES users(id), product_id INTEGER NOT NULL REFERENCES loan_products(id), goods_id INTEGER, cents INTEGER NOT NULL CHECK (cents > 0),
  months INTEGER NOT NULL, monthly INTEGER NOT NULL, total INTEGER NOT NULL, fee INTEGER NOT NULL, purpose TEXT NOT NULL,
  status TEXT NOT NULL DEFAULT 'asked' CHECK (status IN ('comakers', 'asked', 'board', 'granted', 'paid', 'refused')), decided_by INTEGER REFERENCES users(id), at TEXT NOT NULL DEFAULT (date('now'))
);
CREATE UNIQUE INDEX one_open_request ON loans (user_id) WHERE status IN ('comakers', 'asked', 'board');
-- Who answers for a loan, when the borrower doesn't
CREATE TABLE comakers (loan_id INTEGER NOT NULL REFERENCES loans(id), user_id INTEGER NOT NULL REFERENCES users(id), answer INTEGER, PRIMARY KEY (loan_id, user_id));
CREATE TABLE loan_votes (loan_id INTEGER NOT NULL REFERENCES loans(id), user_id INTEGER NOT NULL REFERENCES users(id), yes INTEGER NOT NULL, PRIMARY KEY (loan_id, user_id));
CREATE TABLE questions (id INTEGER PRIMARY KEY, title TEXT NOT NULL, open INTEGER NOT NULL DEFAULT 1);
CREATE TABLE votes (question_id INTEGER NOT NULL REFERENCES questions(id), user_id INTEGER NOT NULL REFERENCES users(id), yes INTEGER NOT NULL, PRIMARY KEY (question_id, user_id));

INSERT INTO users (id, name, email, role) VALUES
  (1, 'Maya Santos', 'maya@coop.example', 'chair'), (2, 'Omar Reyes', 'omar@coop.example', 'cashier'), (3, 'Lina Cruz', 'lina@coop.example', 'officer'),
  (4, 'Carla Diaz', 'carla@coop.example', 'member'), (5, 'Ben Aquino', 'ben@coop.example', 'member'), (6, 'Nico Ramos', 'nico@coop.example', 'pending'),
  (7, 'Ramon Torres', 'ramon@coop.example', 'director'), (8, 'Dina Lim', 'dina@coop.example', 'director');
INSERT INTO loan_products (id, name, about, rate, flat, fee, least, most, months_from, months_to, comakers, board_above, for_goods) VALUES
  (1, 'For anything', 'School fees, repairs, what comes up', 12, 0, 2, 10000, 15000000, 3, 24, 2, 5000000, 0), (2, 'Emergency', 'Quick, when it is urgent', 6, 1, 1, 5000, 3000000, 3, 12, 1, 2500000, 0),
  (3, 'Appliances', 'What the shop sells, in instalments', 10, 1, 1.5, 100000, 10000000, 6, 24, 1, 4000000, 1), (4, 'A fresh start', 'After a flood or a fire, and for small workshops', 4, 0, 0.5, 10000, 8000000, 6, 36, 1, 5000000, 0);
INSERT INTO loans (id, user_id, product_id, cents, months, monthly, total, fee, purpose, status, decided_by) VALUES
  (1, 5, 2, 45000, 6, 7725, 46350, 450, 'A new roof', 'granted', 3), (2, 4, 4, 120000, 12, 10218, 122616, 600, 'Sewing machine', 'asked', NULL), (3, 3, 2, 60000, 6, 10300, 61800, 600, 'School fees', 'asked', NULL),
  (4, 2, 1, 6000000, 24, 282441, 6778584, 120000, 'A workshop behind the house', 'board', NULL);
INSERT INTO comakers VALUES (1, 4, 1), (2, 1, 1), (3, 4, 1), (4, 1, 1), (4, 3, 1);
INSERT INTO loan_votes VALUES (4, 7, 1);
INSERT INTO moves (user_id, account, cents, note, loan_id, by_id) VALUES
  (1, 'savings', 480000, 'Deposit', NULL, 2), (1, 'shares', 250000, 'Shares', NULL, 2), (1, 'term', 500000, 'Six months', NULL, 2), (2, 'savings', 90000, 'Deposit', NULL, 1), (2, 'shares', 2050000, 'Shares', NULL, 1), (3, 'savings', 125000, 'Deposit', NULL, 2), (3, 'shares', 100000, 'Shares', NULL, 2),
  (4, 'savings', 64050, 'Deposit', NULL, 2), (4, 'shares', 80000, 'Shares', NULL, 2), (5, 'savings', 21000, 'Deposit', NULL, 2), (5, 'shares', 30000, 'Shares', NULL, 2), (5, 'loan', 46350, 'Loan: A new roof', 1, 3),
  (7, 'savings', 310000, 'Deposit', NULL, 2), (7, 'shares', 600000, 'Shares', NULL, 2), (8, 'savings', 540000, 'Deposit', NULL, 2), (8, 'shares', 720000, 'Shares', NULL, 2);
INSERT INTO questions (title) VALUES ('Shall the shop open on Sundays?'), ('Shall we buy a second refrigerator?');
INSERT INTO votes VALUES (1, 3, 1), (1, 5, 0);
-- down
DROP TABLE votes; DROP TABLE questions; DROP TABLE loan_votes; DROP TABLE comakers; DROP TABLE moves; DROP TABLE loans; DROP TABLE loan_products; DROP TABLE users;
