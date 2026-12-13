-- Smart Parking System - MySQL schema
CREATE DATABASE IF NOT EXISTS smart_parking CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;
USE smart_parking;

CREATE TABLE IF NOT EXISTS users (
  id           INT UNSIGNED AUTO_INCREMENT PRIMARY KEY,
  name         VARCHAR(100) NOT NULL,
  phone        VARCHAR(20)  NULL,
  plate_number VARCHAR(20)  NULL,
  is_active    TINYINT(1)   NOT NULL DEFAULT 1,
  created_at   TIMESTAMP    NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS cards (
  id         INT UNSIGNED AUTO_INCREMENT PRIMARY KEY,
  uid        VARCHAR(20)  NOT NULL UNIQUE,          -- hex, uppercase, no separators (e.g. 55596D8BEA)
  user_id    INT UNSIGNED NOT NULL,
  is_active  TINYINT(1)   NOT NULL DEFAULT 1,
  created_at TIMESTAMP    NOT NULL DEFAULT CURRENT_TIMESTAMP,
  CONSTRAINT fk_cards_user FOREIGN KEY (user_id) REFERENCES users(id) ON DELETE CASCADE
);

-- Every access attempt is stored, including unknown cards.
CREATE TABLE IF NOT EXISTS access_logs (
  id         BIGINT UNSIGNED AUTO_INCREMENT PRIMARY KEY,
  card_uid   VARCHAR(20)  NOT NULL,
  card_id    INT UNSIGNED NULL,
  user_id    INT UNSIGNED NULL,
  result     ENUM('granted','denied') NOT NULL,
  reason     VARCHAR(30)  NOT NULL,                 -- ok | unknown_card | card_disabled | user_disabled
  created_at TIMESTAMP    NOT NULL DEFAULT CURRENT_TIMESTAMP,
  INDEX idx_logs_created (created_at),
  INDEX idx_logs_uid (card_uid),
  CONSTRAINT fk_logs_card FOREIGN KEY (card_id) REFERENCES cards(id) ON DELETE SET NULL,
  CONSTRAINT fk_logs_user FOREIGN KEY (user_id) REFERENCES users(id) ON DELETE SET NULL
);
