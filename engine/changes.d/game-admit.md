### Fixed

- **Strangers could send the game datagrams** (CLS_AMG) the party port now hands game datagrams to the game only
  from players in the party: the host's roster, the host a guest joined, and the peers the game registers. Others
  are dropped, counted and named once a minute in the log. `BB_PARTY_GAME_ADMIT=0` turns it off (diagnosis only).
