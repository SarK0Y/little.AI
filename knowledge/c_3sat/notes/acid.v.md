# Acid.V (acid.v.c)

- Splitting works like in Acid.3

- Major difference: a5 calcs average sum(clause[j].get_vars()) = b_j for -warm-up (let clause[j] = x\/y\/z, then sum(clause[j].get_vars()) = x+y+z where true == 1 & false == 0 )

  - length of "maybe" chain ain't limited
  - round b_j to nearest integer
  - take only votted values which sat at least two clauses
  - mark wobbly votes -if they move their sign, brute-force their "maybe" tables

   # Possible advantage.

  vector b statistically is more stable, so could be expoited to repair some wobbly vottings.