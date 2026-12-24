CREATE TABLE goods (
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, about TEXT NOT NULL, kind TEXT NOT NULL, price INTEGER NOT NULL CHECK (price > 0), for_members INTEGER NOT NULL CHECK (for_members > 0), stock INTEGER NOT NULL CHECK (stock >= 0),
  by_loan INTEGER NOT NULL DEFAULT 0, warranty INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE orders (
  id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL REFERENCES users(id), goods_id INTEGER NOT NULL REFERENCES goods(id), qty INTEGER NOT NULL CHECK (qty > 0), cents INTEGER NOT NULL, loan_id INTEGER REFERENCES loans(id),
  status TEXT NOT NULL DEFAULT 'ordered' CHECK (status IN ('ordered', 'handed over', 'cancelled')), at TEXT NOT NULL DEFAULT (date('now'))
);
CREATE TABLE raffles (id INTEGER PRIMARY KEY, title TEXT NOT NULL, prize TEXT NOT NULL, price INTEGER NOT NULL, tickets INTEGER NOT NULL, winner_id INTEGER, drawn_by INTEGER REFERENCES users(id));
CREATE TABLE tickets (id INTEGER PRIMARY KEY, raffle_id INTEGER NOT NULL REFERENCES raffles(id), nr INTEGER NOT NULL, user_id INTEGER NOT NULL REFERENCES users(id), UNIQUE (raffle_id, nr));
CREATE TABLE petty (
  id INTEGER PRIMARY KEY, cents INTEGER NOT NULL CHECK (cents <> 0), kind TEXT NOT NULL, payee TEXT NOT NULL, purpose TEXT NOT NULL, by_id INTEGER NOT NULL REFERENCES users(id), at TEXT NOT NULL DEFAULT (date('now'))
);
CREATE TABLE motions (id INTEGER PRIMARY KEY, title TEXT NOT NULL, about TEXT NOT NULL, by_id INTEGER NOT NULL REFERENCES users(id), status TEXT NOT NULL DEFAULT 'open' CHECK (status IN ('open', 'accepted', 'rejected')), at TEXT NOT NULL DEFAULT (date('now')));
CREATE TABLE motion_votes (motion_id INTEGER NOT NULL REFERENCES motions(id), user_id INTEGER NOT NULL REFERENCES users(id), yes INTEGER NOT NULL, PRIMARY KEY (motion_id, user_id));
-- Who works here. What they earn is for those with the permission staff.pay, and for themselves.
CREATE TABLE staff (user_id INTEGER PRIMARY KEY REFERENCES users(id), job TEXT NOT NULL, department TEXT NOT NULL, salary INTEGER NOT NULL);
CREATE TABLE log (id INTEGER PRIMARY KEY, by_id INTEGER REFERENCES users(id), what TEXT NOT NULL, at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M', 'now')));

INSERT INTO goods (id, name, about, kind, price, for_members, stock, by_loan, warranty) VALUES
  (1, 'Refrigerator, 230 l', 'Quiet, with glass shelves', 'Appliances', 2499000, 2249000, 8, 1, 24), (2, 'Washing machine, 8 kg', 'Fills from the top', 'Appliances', 1850000, 1680000, 10, 1, 24), (3, 'Laptop, 14 inches', 'For school and for work', 'Appliances', 3690000, 3350000, 7, 1, 12),
  (4, 'Fan', 'Twelve speeds, and a timer', 'Home', 289000, 249000, 18, 1, 12), (5, 'Rice, 25 kg', 'From farms nearby', 'Food', 165000, 148000, 65, 0, 0), (6, 'Cooking oil, 5 l', 'From coconuts', 'Food', 54000, 48500, 42, 0, 0), (7, 'Coffee, 250 g', 'Roasted on Tuesday', 'Food', 2800, 2300, 3, 0, 0);
INSERT INTO orders (user_id, goods_id, qty, cents, status) VALUES (4, 5, 2, 296000, 'handed over'), (3, 6, 1, 48500, 'ordered');
INSERT INTO raffles (id, title, prize, price, tickets) VALUES (1, 'The big one at the end of the year', 'A television', 10000, 200), (2, 'For those who help', 'Rice for a year', 5000, 5);
INSERT INTO tickets (raffle_id, nr, user_id) VALUES (1, 1, 1), (1, 2, 1), (1, 3, 4), (1, 4, 3), (2, 1, 4), (2, 2, 5);
INSERT INTO petty (cents, kind, payee, purpose, by_id) VALUES (250000, 'Filled up', 'The coop', 'For the month', 1), (-18500, 'Office', 'Paper shop', 'Passbooks and receipts', 2), (-24000, 'Transport', 'City couriers', 'A refrigerator to its new home', 2);
INSERT INTO motions (id, title, about, by_id) VALUES (1, 'A dividend of 6.5 percent', 'On the shares of this year, and 3 percent back on what was bought in the shop', 1), (2, 'Loans for solar panels', 'Lend more for appliances that save electricity', 8);
INSERT INTO motion_votes VALUES (1, 8, 1), (2, 8, 1);
INSERT INTO staff VALUES (2, 'Cashier', 'Desk and shop', 2950000), (3, 'Loan officer', 'Loans', 3800000);
-- down
DROP TABLE log; DROP TABLE staff; DROP TABLE motion_votes; DROP TABLE motions; DROP TABLE petty; DROP TABLE tickets; DROP TABLE raffles; DROP TABLE orders; DROP TABLE goods;
