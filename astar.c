//`which tcc` $CFLAGS -run $0 "$@"; exit $?
#include <stdio.h>
#include <stdlib.h>

#include "../splay/src/splay.c"

// Splay tree node definition and nav functions

struct astar_path {
	// Set during search
	int pos;
	double cost;
	double est_tot;
	struct astar_path *prev;
	// Set during path reconstruction
	struct astar_path *next;
	// Managed by splay tree logic
	struct splay_link seen_link;
	struct splay_link heap_link;
};

enum splay_dir astar_seen_nav(const struct splay_link *a, const struct splay_link *b)
{
	struct astar_path *x = SPLAY_CONTAINER(a, struct astar_path, seen_link);
	struct astar_path *y = SPLAY_CONTAINER(b, struct astar_path, seen_link);

	if (x->pos < y->pos)
		return SPLAY_LEFT;
	if (x->pos > y->pos)
		return SPLAY_RIGHT;
	return SPLAY_HERE;
}

enum splay_dir astar_heap_nav(const struct splay_link *a, const struct splay_link *b)
{
	struct astar_path *x = SPLAY_CONTAINER(a, struct astar_path, heap_link);
	struct astar_path *y = SPLAY_CONTAINER(b, struct astar_path, heap_link);

	if (x->est_tot < y->est_tot)
		return SPLAY_LEFT;
	if (x->est_tot > y->est_tot)
		return SPLAY_RIGHT;
	if (x->pos < y->pos)
		return SPLAY_LEFT;
	if (x->pos > y->pos)
		return SPLAY_RIGHT;
	return SPLAY_HERE;
}


// Generic A* implementation (with `int` as node key)

struct astar_ctx {
	// Provided by user code
	struct astar_path *pool;
	size_t pool_cap;
	double (*cost)(int from, int to);
	double (*heuristic)(int from, int to);
	bool (*foreach_neighbor)(
			int pos,
			bool (*fn)(void *arg, int neighbor),
			void *arg);
	// Managed by A* logic (need not be initialized)
	int destination;
	struct astar_path *visiting;
	size_t pool_pop; 
	struct splay_link *heap_root;
	struct splay_link *seen_root;
};

bool astar_visit(struct astar_ctx *ctx, struct astar_path *node);
struct astar_path *astar(struct astar_ctx *ctx, int start, int end)
{
	// Initialize context (clear pool and splay trees)
	ctx->heap_root = NULL;
	ctx->seen_root = NULL;
	ctx->pool_pop = 0;
	ctx->destination = end; 

	// Insert start position as first candidate
	struct astar_path *candidate = &ctx->pool[ctx->pool_pop++];
	candidate->pos = start;
	candidate->prev = NULL;
	candidate->est_tot = ctx->heuristic(start, end);
	(void)splay_insert(&ctx->seen_root, astar_seen_nav, &candidate->seen_link);
	(void)splay_insert(&ctx->heap_root, astar_heap_nav, &candidate->heap_link);

	// Until reaching the destination:
	while (candidate->pos != end) {
		// Visit candidate
		if (!astar_visit(ctx, candidate))
			return NULL;

		// Remove next candidate from the heap
		struct splay_link *ln = splay_delete(&ctx->heap_root, splay_nav_to_min, NULL);
		if (ln == NULL)
			return NULL;
		candidate = SPLAY_CONTAINER(ln, struct astar_path, heap_link);
	}

	// Once found, recover the path in reverse from the destination
	candidate->next = NULL;
	while (candidate->prev != NULL) {
		candidate->prev->next = candidate;
		candidate = candidate->prev;
	}
	return candidate;
}

bool astar_add_to_heap(struct astar_ctx *ctx, int neighbor);
bool astar_visit(struct astar_ctx *ctx, struct astar_path *node)
{
	// Add each of the neighbors to the heap
	ctx->visiting = node;
	return ctx->foreach_neighbor(node->pos, (bool (*)(void *,int))astar_add_to_heap, ctx);
}

bool astar_add_to_heap(struct astar_ctx *ctx, int neighbor)
{
	if (ctx->pool_pop >= ctx->pool_cap)
		return false;

	struct astar_path *n = &ctx->pool[ctx->pool_pop++];
	n->pos = neighbor;
	n->prev = ctx->visiting;
	n->cost = n->prev->cost + ctx->cost(n->prev->pos, n->pos);
	n->est_tot = n->cost + ctx->heuristic(neighbor, ctx->destination);

	// Have we seen this node before?
	struct splay_link *l = splay_insert(&ctx->seen_root, astar_seen_nav, &n->seen_link);
	if (l == NULL) {
		// No; insert into heap
		(void)splay_insert(&ctx->heap_root, astar_heap_nav, &n->heap_link);
		return true;
	} else {
		// Yes; no need to keep the path node we allocated
		ctx->pool_pop--;

		// But did we discover a new best path to this node?
		struct astar_path *m = SPLAY_CONTAINER(l, struct astar_path, seen_link);
		if (m->est_tot <= n->est_tot) {
			// No; nothing to do
			return true;
		}

		// Update cost
		bool was_in_heap = (NULL != splay_delete(&ctx->heap_root, astar_heap_nav, &m->heap_link));
		m->prev = n->prev;
		m->cost = n->cost;
		m->est_tot = n->est_tot;
		if (was_in_heap)
			splay_insert(&ctx->heap_root, astar_heap_nav, &m->heap_link);
		return true;
	}
}


// RNG

#include <math.h>
#include <stdint.h>

uint64_t cbrng(uint64_t key, uint64_t ctr)
{
	// https://prng.di.unimi.it/splitmix64.c
	uint64_t z = (key + ctr * 0x9e3779b97f4a7c15);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
	z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
	return z ^ (z >> 31);
}

double cbrngf(uint64_t key, uint64_t ctr)
{
	// https://prng.di.unimi.it/
	// "Generating uniform doubles in the unit interval"
	return (cbrng(key, ctr) >> 11) * 0x1.0p-53;
}


// Timing

#include <time.h>

double now()
{
	struct timespec t;
	if (0 > clock_gettime(CLOCK_MONOTONIC, &t))
		return NAN;
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}


// Grid A* test
#include <inttypes.h>
#include <sys/random.h>

#define WIDTH 200
#define HEIGHT 50
double grid_dist_euclidean(int from, int to)
{
	int dx = (to % WIDTH) - (from % WIDTH);
	int dy = (to / WIDTH) - (from / WIDTH);

	return sqrt(dx * dx + dy * dy);
}

double grid_dist_taxicab(int from, int to)
{
	int dx = abs((to % WIDTH) - (from % WIDTH));
	int dy = abs((to / WIDTH) - (from / WIDTH));

	return dx + dy;
}

double grid_dist_chebyshev(int from, int to)
{
	int dx = abs((to % WIDTH) - (from % WIDTH));
	int dy = abs((to / WIDTH) - (from / WIDTH));

	return dx > dy ? dx : dy;
}


#define WALL_FRAC 0.5
uint64_t seed = 0xdeadbeef;
int wall_except = 0;
bool wall(int n)
{
	if (n == wall_except)
		return false;

	int x = (n % WIDTH);
	int y = (n / WIDTH);

	// Border
	if (x == 0 || x == WIDTH - 1)
		return true;
	if (y == 0 || y == HEIGHT - 1)
		return true;

	// Center wall
	if (x == WIDTH / 2 && (5 < y && y < HEIGHT-1 - 5))
		return true;

	// Random texture
	if (cbrngf(seed, n) < WALL_FRAC)
		return true;

	return false;
}

bool grid_foreach_neighbor(int pos, bool (*fn)(void *arg, int neighbor), void *arg)
{
	int x0 = pos % WIDTH, y0 = pos / WIDTH;
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			int x1 = x0 + dx, y1 = y0 + dy;
			if (dx == 0 && dy == 0)
				continue;
			if (!(0 <= x1 && x1 < WIDTH))
				continue;
			if (!(0 <= y1 && y1 < HEIGHT))
				continue;
			int neighbor = x1 + y1 * WIDTH;
			if (wall(neighbor))
				continue;
			if (!fn(arg, neighbor))
				return false;
		}
	}
	return true;
}

static struct astar_path pool[WIDTH * HEIGHT + 1];
static struct astar_ctx grid_ctx = {
	.pool = pool,
	.pool_cap = sizeof(pool) / sizeof(pool[0]),
	.cost = grid_dist_chebyshev,
	.heuristic = grid_dist_taxicab,
	.foreach_neighbor = grid_foreach_neighbor
};

int rand_pos(uint64_t key, int x0, int y0, int x1, int y1)
{
	return x0 + cbrng(key, 0) % (x1 - x0)
		+ (y0 + cbrng(key, 1) % (y1 - y0)) * WIDTH;
}

int main(int argc, char **argv)
{
	(void)getrandom(&seed, sizeof(seed), 0);
	if (argc > 1)
		sscanf(argv[1], "%"SCNx64, &seed);

	int start = rand_pos(seed+1, 1, 1, WIDTH/2 - 1, HEIGHT - 1);
	int end = rand_pos(seed+2, WIDTH/2 - 1, 1, WIDTH - 1, HEIGHT - 1);
	wall_except = end;

	double dt = now();
	struct astar_path *path = astar(&grid_ctx, start, end);
	dt = now() - dt;

	// Display
	printf("\033[2J");
	for (int y = 0; y < HEIGHT; y++) {
		for (int x = 0; x < WIDTH; x++) {
			int n = x + y * WIDTH;
			if (!wall(n))
				continue;
			printf("\033[%d;%dH#", y + 1, x + 1);
		}
	}

	printf("\033[2;37m");
	for (int i = 0; i < grid_ctx.pool_pop; i++) {
		int pos = grid_ctx.pool[i].pos;
		printf("\033[%d;%dH.", pos / WIDTH + 1, pos % WIDTH + 1);
	}
	printf("\033[m");

	printf("\033[31m");
	while (path != NULL) {
		int pos = path->pos;
		printf("\033[%d;%dH*", pos / WIDTH + 1, pos % WIDTH + 1);
		path = path->next;
	}
	printf("\033[1m");
	printf("\033[%d;%dH*", (start / WIDTH) + 1, (start % WIDTH) + 1);
	printf("\033[%d;%dH*", (end / WIDTH) + 1, (end % WIDTH) + 1);
	printf("\033[m");

	printf("\033[%d;%dH", HEIGHT + 1, 0);
	printf("Discovered %zu nodes in %f s\n", grid_ctx.pool_pop, dt);
	printf("Seed: %"PRIx64"\n", seed);

	return 0;
}
