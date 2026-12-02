/* Casino + Glowest SWCR: same vote/fix/reduce pipeline, but the reduced CNF is
 * solved by glowest.swcr instead of plain glowest. */
#include "sat.h"

bool solver_init_casino_glowest_swcr(Solver *s, const SolverConfig *cfg){
    return solver_init_casino_impl(s, cfg, true);
}
