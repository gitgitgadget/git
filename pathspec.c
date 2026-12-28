#define USE_THE_REPOSITORY_VARIABLE

#include "git-compat-util.h"
#include "abspath.h"
#include "parse.h"
#include "dir.h"
#include "environment.h"
#include "gettext.h"
#include "pathspec.h"
#include "attr.h"
#include "read-cache.h"
#include "repository.h"
#include "setup.h"
#include "strvec.h"
#include "symlinks.h"
#include "quote.h"
#include "wildmatch.h"

/*
 * Finds which of the given pathspecs match items in the index.
 *
 * For each pathspec, sets the corresponding entry in the seen[] array
 * (which should be specs items long, i.e. the same size as pathspec)
 * to the nature of the "closest" (i.e. most specific) match found for
 * that pathspec in the index, if it was a closer type of match than
 * the existing entry.  As an optimization, matching is skipped
 * altogether if seen[] already only contains non-zero entries.
 *
 * If seen[] has not already been written to, it may make sense
 * to use find_pathspecs_matching_against_index() instead.
 */
void add_pathspec_matches_against_index(const struct pathspec *pathspec,
					struct index_state *istate,
					char *seen,
					enum ps_skip_worktree_action sw_action)
{
	int num_unmatched = 0;

	/*
	 * Since we are walking the index as if we were walking the directory,
	 * we have to mark the matched pathspec as seen; otherwise we will
	 * mistakenly think that the user gave a pathspec that did not match
	 * anything.
	 */
	for (int i = 0; i < pathspec->nr; i++)
		if (!seen[i])
			num_unmatched++;
	if (!num_unmatched)
		return;
	for (unsigned int i = 0; i < istate->cache_nr; i++) {
		const struct cache_entry *ce = istate->cache[i];
		if (sw_action == PS_IGNORE_SKIP_WORKTREE &&
		    (ce_skip_worktree(ce) || !path_in_sparse_checkout(ce->name, istate)))
			continue;
		ce_path_match(istate, ce, pathspec, seen);
	}
}

/*
 * Finds which of the given pathspecs match items in the index.
 *
 * This is a one-shot wrapper around add_pathspec_matches_against_index()
 * which allocates, populates, and returns a seen[] array indicating the
 * nature of the "closest" (i.e. most specific) matches which each of the
 * given pathspecs achieves against all items in the index.
 */
char *find_pathspecs_matching_against_index(const struct pathspec *pathspec,
					    struct index_state *istate,
					    enum ps_skip_worktree_action sw_action)
{
	char *seen = xcalloc(pathspec->nr, 1);
	add_pathspec_matches_against_index(pathspec, istate, seen, sw_action);
	return seen;
}

char *find_pathspecs_matching_skip_worktree(const struct pathspec *pathspec)
{
	struct index_state *istate = the_repository->index;
	char *seen = xcalloc(pathspec->nr, 1);
	unsigned int i;

	for (i = 0; i < istate->cache_nr; i++) {
		struct cache_entry *ce = istate->cache[i];
		if (ce_skip_worktree(ce) || !path_in_sparse_checkout(ce->name, istate))
		    ce_path_match(istate, ce, pathspec, seen);
	}

	return seen;
}

/*
 * Magic pathspec
 *
 * Possible future magic semantics include stuff like:
 *
 *	{ PATHSPEC_RECURSIVE, '*', "recursive" },
 *	{ PATHSPEC_REGEXP, '\0', "regexp" },
 *
 */

static struct pathspec_magic {
	unsigned bit;
	char mnemonic; /* this cannot be ':'! */
	const char *name;
} pathspec_magic[] = {
	{ PATHSPEC_FROMTOP,  '/', "top" },
	{ PATHSPEC_LITERAL, '\0', "literal" },
	{ PATHSPEC_GLOB,    '\0', "glob" },
	{ PATHSPEC_ICASE,   '\0', "icase" },
	{ PATHSPEC_EXCLUDE,  '!', "exclude" },
	{ PATHSPEC_ATTR,    '\0', "attr" },
};

static void prefix_magic(struct strbuf *sb, int prefixlen,
			 unsigned magic, const char *element)
{
	/* No magic was found in element, just add prefix magic */
	if (!magic) {
		strbuf_addf(sb, ":(prefix:%d)", prefixlen);
		return;
	}

	/*
	 * At this point, we know that parse_element_magic() was able
	 * to extract some pathspec magic from element. So we know
	 * element is correctly formatted in either shorthand or
	 * longhand form
	 */
	if (element[1] != '(') {
		/* Process an element in shorthand form (e.g. ":!/<match>") */
		strbuf_addstr(sb, ":(");
		for (unsigned int i = 0; i < ARRAY_SIZE(pathspec_magic); i++) {
			if ((magic & pathspec_magic[i].bit) &&
			    pathspec_magic[i].mnemonic) {
				if (sb->buf[sb->len - 1] != '(')
					strbuf_addch(sb, ',');
				strbuf_addstr(sb, pathspec_magic[i].name);
			}
		}
	} else {
		/* For the longhand form, we copy everything up to the final ')' */
		size_t len = strchr(element, ')') - element;
		strbuf_add(sb, element, len);
	}
	strbuf_addf(sb, ",prefix:%d)", prefixlen);
}

static size_t strcspn_escaped(const char *s, const char *stop)
{
	const char *i;

	for (i = s; *i; i++) {
		/* skip the escaped character */
		if (i[0] == '\\' && i[1]) {
			i++;
			continue;
		}

		if (strchr(stop, *i))
			break;
	}
	return i - s;
}

static inline int invalid_value_char(const char ch)
{
	if (isalnum(ch) || strchr(",-_", ch))
		return 0;
	return -1;
}

static char *attr_value_unescape(const char *value)
{
	const char *src;
	char *dst, *ret;

	ret = xmallocz(strlen(value));
	for (src = value, dst = ret; *src; src++, dst++) {
		if (*src == '\\') {
			if (!src[1])
				die(_("Escape character '\\' not allowed as "
				      "last character in attr value"));
			src++;
		}
		if (invalid_value_char(*src))
			die("cannot use '%c' for value matching", *src);
		*dst = *src;
	}
	*dst = '\0';
	return ret;
}

static void parse_pathspec_attr_match(struct pathspec_item *item, const char *value)
{
	struct string_list_item *si;
	struct string_list list = STRING_LIST_INIT_DUP;

	if (item->attr_check || item->attr_match)
		die(_("Only one 'attr:' specification is allowed."));

	if (!value || !*value)
		die(_("attr spec must not be empty"));

	string_list_split_f(&list, value, " ", -1, STRING_LIST_SPLIT_NONEMPTY);

	item->attr_check = attr_check_alloc();
	CALLOC_ARRAY(item->attr_match, list.nr);

	for_each_string_list_item(si, &list) {
		size_t attr_len;
		char *attr_name;
		const struct git_attr *a;

		int j = item->attr_match_nr++;
		const char *attr = si->string;
		struct attr_match *am = &item->attr_match[j];

		switch (*attr) {
		case '!':
			am->match_mode = MATCH_UNSPECIFIED;
			attr++;
			attr_len = strlen(attr);
			break;
		case '-':
			am->match_mode = MATCH_UNSET;
			attr++;
			attr_len = strlen(attr);
			break;
		default:
			attr_len = strcspn(attr, "=");
			if (attr[attr_len] != '=')
				am->match_mode = MATCH_SET;
			else {
				const char *v = &attr[attr_len + 1];
				am->match_mode = MATCH_VALUE;
				am->value = attr_value_unescape(v);
			}
			break;
		}

		attr_name = xmemdupz(attr, attr_len);
		a = git_attr(attr_name);
		if (!a)
			die(_("invalid attribute name %s"), attr_name);

		attr_check_append(item->attr_check, a);

		free(attr_name);
	}

	if (item->attr_check->nr != item->attr_match_nr)
		BUG("should have same number of entries");

	string_list_clear(&list, 0);
}

static inline int get_literal_global(void)
{
	static int literal = -1;

	if (literal < 0)
		literal = git_env_bool(GIT_LITERAL_PATHSPECS_ENVIRONMENT, 0);

	return literal;
}

static inline int get_glob_global(void)
{
	static int glob = -1;

	if (glob < 0)
		glob = git_env_bool(GIT_GLOB_PATHSPECS_ENVIRONMENT, 0);

	return glob;
}

static inline int get_noglob_global(void)
{
	static int noglob = -1;

	if (noglob < 0)
		noglob = git_env_bool(GIT_NOGLOB_PATHSPECS_ENVIRONMENT, 0);

	return noglob;
}

static inline int get_icase_global(void)
{
	static int icase = -1;

	if (icase < 0)
		icase = git_env_bool(GIT_ICASE_PATHSPECS_ENVIRONMENT, 0);

	return icase;
}

static int get_global_magic(int element_magic)
{
	int global_magic = 0;

	if (get_literal_global())
		global_magic |= PATHSPEC_LITERAL;

	/* --glob-pathspec is overridden by :(literal) */
	if (get_glob_global() && !(element_magic & PATHSPEC_LITERAL))
		global_magic |= PATHSPEC_GLOB;

	if (get_glob_global() && get_noglob_global())
		die(_("global 'glob' and 'noglob' pathspec settings are incompatible"));

	if (get_icase_global())
		global_magic |= PATHSPEC_ICASE;

	if ((global_magic & PATHSPEC_LITERAL) &&
	    (global_magic & ~PATHSPEC_LITERAL))
		die(_("global 'literal' pathspec setting is incompatible "
		      "with all other global pathspec settings"));

	/* --noglob-pathspec adds :(literal) _unless_ :(glob) is specified */
	if (get_noglob_global() && !(element_magic & PATHSPEC_GLOB))
		global_magic |= PATHSPEC_LITERAL;

	return global_magic;
}

/*
 * Parse the pathspec element looking for long magic
 *
 * saves all magic in 'magic'
 * if prefix magic is used, save the prefix length in 'prefix_len'
 * returns the position in 'elem' after all magic has been parsed
 */
static const char *parse_long_magic(unsigned *magic, int *prefix_len,
				    struct pathspec_item *item,
				    const char *elem)
{
	const char *pos;
	const char *nextat;

	for (pos = elem + 2; *pos && *pos != ')'; pos = nextat) {
		size_t len = strcspn_escaped(pos, ",)");
		unsigned int i;

		if (pos[len] == ',')
			nextat = pos + len + 1; /* handle ',' */
		else
			nextat = pos + len; /* handle ')' and '\0' */

		if (!len)
			continue;

		if (starts_with(pos, "prefix:")) {
			char *endptr;
			*prefix_len = strtol(pos + 7, &endptr, 10);
			if ((size_t)(endptr - pos) != len)
				die(_("invalid parameter for pathspec magic 'prefix'"));
			continue;
		}

		if (starts_with(pos, "attr:")) {
			char *attr_body = xmemdupz(pos + 5, len - 5);
			parse_pathspec_attr_match(item, attr_body);
			*magic |= PATHSPEC_ATTR;
			free(attr_body);
			continue;
		}

		for (i = 0; i < ARRAY_SIZE(pathspec_magic); i++) {
			if (strlen(pathspec_magic[i].name) == len &&
			    !strncmp(pathspec_magic[i].name, pos, len)) {
				*magic |= pathspec_magic[i].bit;
				break;
			}
		}

		if (ARRAY_SIZE(pathspec_magic) <= i)
			die(_("Invalid pathspec magic '%.*s' in '%s'"),
			    (int) len, pos, elem);
	}

	if (*pos != ')')
		die(_("Missing ')' at the end of pathspec magic in '%s'"),
		    elem);
	pos++;

	return pos;
}

/*
 * Parse the pathspec element looking for short magic
 *
 * saves all magic in 'magic'
 * returns the position in 'elem' after all magic has been parsed
 */
static const char *parse_short_magic(unsigned *magic, const char *elem)
{
	const char *pos;

	for (pos = elem + 1; *pos && *pos != ':'; pos++) {
		char ch = *pos;
		unsigned int i;

		/* Special case alias for '!' */
		if (ch == '^') {
			*magic |= PATHSPEC_EXCLUDE;
			continue;
		}

		if (!is_pathspec_magic(ch))
			break;

		for (i = 0; i < ARRAY_SIZE(pathspec_magic); i++) {
			if (pathspec_magic[i].mnemonic == ch) {
				*magic |= pathspec_magic[i].bit;
				break;
			}
		}

		if (ARRAY_SIZE(pathspec_magic) <= i)
			die(_("Unimplemented pathspec magic '%c' in '%s'"),
			    ch, elem);
	}

	if (*pos == ':')
		pos++;

	return pos;
}

static const char *parse_element_magic(unsigned *magic, int *prefix_len,
				       struct pathspec_item *item,
				       const char *elem)
{
	if (elem[0] != ':' || get_literal_global())
		return elem; /* nothing to do */
	else if (elem[1] == '(')
		/* longhand */
		return parse_long_magic(magic, prefix_len, item, elem);
	else
		/* shorthand */
		return parse_short_magic(magic, elem);
}

/*
 * Perform the initialization of a pathspec_item based on a pathspec element.
 */
static void init_pathspec_item(struct pathspec_item *item, unsigned flags,
			       const char *prefix, int prefixlen,
			       const char *elt)
{
	unsigned magic = 0, element_magic = 0;
	const char *copyfrom = elt;
	char *match;
	int pathspec_prefix = -1;

	item->attr_check = NULL;
	item->attr_match = NULL;
	item->attr_match_nr = 0;

	/* PATHSPEC_LITERAL_PATH ignores magic */
	if (flags & PATHSPEC_LITERAL_PATH) {
		magic = PATHSPEC_LITERAL;
	} else {
		copyfrom = parse_element_magic(&element_magic,
					       &pathspec_prefix,
					       item,
					       elt);
		magic |= element_magic;
		magic |= get_global_magic(element_magic);
	}

	item->magic = magic;

	if (pathspec_prefix >= 0 &&
	    (prefixlen || (prefix && *prefix)))
		BUG("'prefix' magic is supposed to be used at worktree's root");

	if ((magic & PATHSPEC_LITERAL) && (magic & PATHSPEC_GLOB))
		die(_("%s: 'literal' and 'glob' are incompatible"), elt);

	/* Create match string which will be used for pathspec matching */
	if (pathspec_prefix >= 0) {
		match = xstrdup(copyfrom);
		prefixlen = pathspec_prefix;
	} else if (magic & PATHSPEC_FROMTOP) {
		match = xstrdup(copyfrom);
		prefixlen = 0;
	} else {
		match = prefix_path_gently(the_repository, prefix, prefixlen,
					   &prefixlen, copyfrom);
		if (!match) {
			const char *hint_path;

			if ((flags & PATHSPEC_NO_REPOSITORY) || !have_git_dir())
				die(_("'%s' is outside the directory tree"),
				    copyfrom);
			hint_path = repo_get_work_tree(the_repository);
			if (!hint_path)
				hint_path = repo_get_git_dir(the_repository);
			die(_("%s: '%s' is outside repository at '%s'"), elt,
			    copyfrom, absolute_path(hint_path));
		}
	}

	item->match = match;
	item->len = strlen(item->match);
	item->prefix = prefixlen;

	/*
	 * Prefix the pathspec (keep all magic) and assign to
	 * original. Useful for passing to another command.
	 */
	if ((flags & PATHSPEC_PREFIX_ORIGIN) &&
	    !get_literal_global()) {
		struct strbuf sb = STRBUF_INIT;

		/* Preserve the actual prefix length of each pattern */
		prefix_magic(&sb, prefixlen, element_magic, elt);

		strbuf_addstr(&sb, match);
		item->original = strbuf_detach(&sb, NULL);
	} else {
		item->original = xstrdup(elt);
	}

	if (magic & PATHSPEC_LITERAL) {
		item->nowildcard_len = item->len;
	} else {
		item->nowildcard_len = simple_length(item->match);
		if (item->nowildcard_len < prefixlen)
			item->nowildcard_len = prefixlen;
	}

	item->flags = 0;
	if (magic & PATHSPEC_GLOB) {
		/*
		 * FIXME: should we enable ONESTAR in _GLOB for
		 * pattern "* * / * . c"?
		 */
	} else {
		if (item->nowildcard_len < item->len &&
		    item->match[item->nowildcard_len] == '*' &&
		    no_wildcard(item->match + item->nowildcard_len + 1))
			item->flags |= PATHSPEC_ONESTAR;
	}

	/* sanity checks, pathspec matchers assume these are sane */
	if (item->nowildcard_len > item->len ||
	    item->prefix         > item->len) {
		BUG("error initializing pathspec_item");
	}
}

static int pathspec_item_cmp(const void *a_, const void *b_)
{
	struct pathspec_item *a, *b;

	a = (struct pathspec_item *)a_;
	b = (struct pathspec_item *)b_;
	return strcmp(a->match, b->match);
}

void pathspec_magic_names(unsigned magic, struct strbuf *out)
{
	unsigned int i;
	for (i = 0; i < ARRAY_SIZE(pathspec_magic); i++) {
		const struct pathspec_magic *m = pathspec_magic + i;
		if (!(magic & m->bit))
			continue;
		if (out->len)
			strbuf_addstr(out, ", ");

		if (m->mnemonic)
			strbuf_addf(out, _("'%s' (mnemonic: '%c')"),
				    m->name, m->mnemonic);
		else
			strbuf_addf(out, "'%s'", m->name);
	}
}

static void NORETURN unsupported_magic(const char *pattern,
				       unsigned magic)
{
	struct strbuf sb = STRBUF_INIT;
	pathspec_magic_names(magic, &sb);
	/*
	 * We may want to substitute "this command" with a command
	 * name. E.g. when "git add -p" or "git add -i" dies when running
	 * "checkout -p"
	 */
	die(_("%s: pathspec magic not supported by this command: %s"),
	    pattern, sb.buf);
}

#define PATHSPEC_LITERAL_INDEX_MIN 16
#define PATHSPEC_LITERAL_INDEX_MAGIC \
	(PATHSPEC_FROMTOP | PATHSPEC_LITERAL | PATHSPEC_GLOB)

static void free_literal_pathspec_index(struct pathspec *pathspec)
{
	if (!pathspec->literal_index)
		return;
	pthread_mutex_destroy(&pathspec->literal_index->ancestors_mutex);
	free(pathspec->literal_index->exact);
	free(pathspec->literal_index->ancestors);
	free(pathspec->literal_index->next);
	FREE_AND_NULL(pathspec->literal_index);
}

static void record_len_stats(uint32_t len, uint32_t *min_len,
			     uint32_t *max_len, uint64_t *len_mask)
{
	if (len < *min_len)
		*min_len = len;
	if (len > *max_len)
		*max_len = len;
	if (len < 64)
		*len_mask |= (uint64_t)1 << len;
}

static void ancestor_table_grow(struct pathspec_literal_index *idx)
{
	size_t old_cap = idx->ancestors ? (size_t)idx->ancestor_mask + 1 : 0;
	size_t new_cap = old_cap ? old_cap * 2 : 64;
	struct pathspec_literal_entry *new_table;
	uint32_t new_mask = (uint32_t)(new_cap - 1);
	size_t s;

	ALLOC_ARRAY(new_table, new_cap);
	for (s = 0; s < new_cap; s++)
		new_table[s].item_idx = -1;

	for (s = 0; s < old_cap; s++) {
		const struct pathspec_literal_entry *old = &idx->ancestors[s];
		uint32_t slot;

		if (old->item_idx < 0)
			continue;
		slot = old->hash & new_mask;
		while (new_table[slot].item_idx >= 0)
			slot = (slot + 1) & new_mask;
		new_table[slot] = *old;
	}

	free(idx->ancestors);
	idx->ancestors = new_table;
	idx->ancestor_mask = new_mask;
}

static int ancestor_table_insert(struct pathspec_literal_index *idx,
				 const struct pathspec_item *items,
				 size_t *ancestor_nr,
				 uint32_t hash, const char *key,
				 uint32_t key_len, int32_t item_idx)
{
	uint32_t slot;

	if (!idx->ancestors ||
	    (*ancestor_nr + 1) * 2 > (size_t)idx->ancestor_mask + 1) {
		if (idx->ancestors &&
		    (size_t)idx->ancestor_mask + 1 > (size_t)UINT32_MAX / 2)
			return -1;
		ancestor_table_grow(idx);
	}

	slot = hash & idx->ancestor_mask;
	for (;; slot = (slot + 1) & idx->ancestor_mask) {
		struct pathspec_literal_entry *e = &idx->ancestors[slot];

		if (e->item_idx < 0) {
			e->hash = hash;
			e->key_len = key_len;
			e->item_idx = item_idx;
			e->flags = 0;
			(*ancestor_nr)++;
			record_len_stats(key_len, &idx->min_ancestor_len,
					 &idx->max_ancestor_len,
					 &idx->ancestor_len_mask);
			return 1;
		}
		if (e->hash == hash && e->key_len == key_len &&
		    !memcmp(items[e->item_idx].match, key, key_len))
			return 0;
	}
}

static inline int literal_ancestors_load(struct pathspec_literal_index *idx)
{
#if !HAVE_THREADS
	return idx->ancestors_built;
#elif defined(__GNUC__) || defined(__clang__)
	return __atomic_load_n(&idx->ancestors_built, __ATOMIC_ACQUIRE);
#else
	int val;

	pthread_mutex_lock(&idx->ancestors_mutex);
	val = idx->ancestors_built;
	pthread_mutex_unlock(&idx->ancestors_mutex);
	return val;
#endif
}

static inline void literal_ancestors_store(struct pathspec_literal_index *idx, int val)
{
#if !HAVE_THREADS
	idx->ancestors_built = val;
#elif defined(__GNUC__) || defined(__clang__)
	__atomic_store_n(&idx->ancestors_built, val, __ATOMIC_RELEASE);
#else
	idx->ancestors_built = val; /* caller holds idx->ancestors_mutex */
#endif
}

int pathspec_ensure_literal_ancestors(const struct pathspec *pathspec)
{
	struct pathspec_literal_index *idx = pathspec->literal_index;
	size_t ancestor_nr = 0;
	int i, state;

	if (!idx)
		return 0;
	state = literal_ancestors_load(idx);
	if (state)
		return state > 0;

	pthread_mutex_lock(&idx->ancestors_mutex);
	if (idx->ancestors_built) {
		state = idx->ancestors_built;
		goto unlock;
	}

	for (i = 0; i < pathspec->nr; i++) {
		const struct pathspec_item *item = &pathspec->items[i];
		int key_len = pathspec_literal_key_len(item->match, item->len);
		uint32_t raw_hash = PATHSPEC_FNV_OFFSET;
		int slash_pos[64];
		uint32_t slash_hash[64];
		int n_slashes = 0, pos, s;
		int overflow = 0;

		for (pos = 0; pos < key_len; pos++) {
			unsigned char c = (unsigned char)item->match[pos];

			if (c == '/' && pos > 0) {
				if (n_slashes < 64) {
					slash_pos[n_slashes] = pos;
					slash_hash[n_slashes] =
						pathspec_literal_hash_finalize(raw_hash);
					n_slashes++;
				} else {
					overflow = 1;
				}
			}
			raw_hash = pathspec_hash_step(raw_hash, c);
		}

		/*
		 * Pre-size to exact table capacity on first directory seen to
		 * avoid repeated small rehashes on large pathspec sets.
		 */
		if (n_slashes && !idx->ancestors) {
			size_t init_cap = (size_t)idx->exact_mask + 1;
			struct pathspec_literal_entry *table;
			size_t k;

			ALLOC_ARRAY(table, init_cap);
			for (k = 0; k < init_cap; k++)
				table[k].item_idx = -1;
			idx->ancestors = table;
			idx->ancestor_mask = idx->exact_mask;
		}

		if (overflow) {
			raw_hash = PATHSPEC_FNV_OFFSET;
			for (pos = 0; pos < key_len; pos++) {
				unsigned char c = (unsigned char)item->match[pos];

				if (c == '/' && pos > 0) {
					uint32_t h = pathspec_literal_hash_finalize(raw_hash);
					if (ancestor_table_insert(idx, pathspec->items,
								  &ancestor_nr, h,
								  item->match,
								  (uint32_t)pos, i) < 0)
						goto fail;
				}
				raw_hash = pathspec_hash_step(raw_hash, c);
			}
			continue;
		}

		/*
		 * Walk deepest-to-shallowest: if a directory is already in the
		 * table, all of its parents are guaranteed to be there too.
		 */
		for (s = n_slashes - 1; s >= 0; s--) {
			int ins = ancestor_table_insert(idx, pathspec->items,
							&ancestor_nr,
							slash_hash[s],
							item->match,
							(uint32_t)slash_pos[s], i);
			if (ins < 0)
				goto fail;
			if (ins == 0)
				break;
		}
	}

	state = 1;
	literal_ancestors_store(idx, state);
	goto unlock;

fail:
	FREE_AND_NULL(idx->ancestors);
	idx->ancestor_mask = 0;
	idx->min_ancestor_len = UINT32_MAX;
	idx->max_ancestor_len = 0;
	idx->ancestor_len_mask = 0;
	state = -1;
	literal_ancestors_store(idx, state);
unlock:
	pthread_mutex_unlock(&idx->ancestors_mutex);
	return state > 0;
}

static void dup_literal_pathspec_index(struct pathspec *dst,
				       const struct pathspec *src)
{
	struct pathspec_literal_index *sidx = src->literal_index;
	struct pathspec_literal_index *didx;
	size_t exact_cap;

	if (!sidx)
		return;

	didx = xmalloc(sizeof(*didx));
	*didx = *sidx;
	pthread_mutex_init(&didx->ancestors_mutex, NULL);
	exact_cap = (size_t)sidx->exact_mask + 1;
	DUP_ARRAY(didx->exact, sidx->exact, exact_cap);
	if (literal_ancestors_load(sidx) > 0 && sidx->ancestors) {
		size_t ancestor_cap = (size_t)sidx->ancestor_mask + 1;
		DUP_ARRAY(didx->ancestors, sidx->ancestors, ancestor_cap);
		didx->ancestors_built = 1;
	} else {
		didx->ancestors = NULL;
		didx->ancestor_mask = 0;
		didx->min_ancestor_len = UINT32_MAX;
		didx->max_ancestor_len = 0;
		didx->ancestor_len_mask = 0;
		didx->ancestors_built = 0;
	}
	DUP_ARRAY(didx->next, sidx->next, dst->nr);
	dst->literal_index = didx;
}

void pathspec_build_literal_index(struct pathspec *pathspec)
{
	struct pathspec_literal_index *idx;
	size_t table_size, s;
	int i;

	if (pathspec->literal_index)
		return;

	if (pathspec->nr < PATHSPEC_LITERAL_INDEX_MIN ||
	    pathspec->has_wildcard ||
	    (pathspec->magic & ~PATHSPEC_LITERAL_INDEX_MAGIC))
		return;

	/*
	 * Trailing "//" (possible with :(top)) cannot be normalized by
	 * stripping a single '/', so fall back to the linear matcher.
	 */
	for (i = 0; i < pathspec->nr; i++) {
		const struct pathspec_item *item = &pathspec->items[i];

		if (item->len >= 2 &&
		    item->match[item->len - 1] == '/' &&
		    item->match[item->len - 2] == '/')
			return;
	}

	table_size = 32;
	while (table_size < (size_t)pathspec->nr * 2) {
		if (table_size > (size_t)UINT32_MAX / 2)
			return;
		table_size <<= 1;
	}

	idx = xcalloc(1, sizeof(*idx));
	pthread_mutex_init(&idx->ancestors_mutex, NULL);
	idx->exact_mask = (uint32_t)(table_size - 1);
	idx->min_key_len = UINT32_MAX;
	idx->min_ancestor_len = UINT32_MAX;
	idx->empty_head = -1;
	ALLOC_ARRAY(idx->exact, table_size);
	ALLOC_ARRAY(idx->next, pathspec->nr);

	for (s = 0; s < table_size; s++)
		idx->exact[s].item_idx = -1;

	/*
	 * Insert in ascending order and prepend duplicates so duplicate key
	 * chains and empty_head visit items in descending index order in O(1)
	 * per item, matching do_match_pathspec()'s linear loop.
	 */
	for (i = 0; i < pathspec->nr; i++) {
		const struct pathspec_item *item = &pathspec->items[i];
		int key_len = pathspec_literal_key_len(item->match, item->len);
		uint32_t flag = (key_len < item->len) ?
				PATHSPEC_LITERAL_EXACT_WITH_SLASH :
				PATHSPEC_LITERAL_EXACT_NO_SLASH;
		uint32_t final_hash, slot;

		if (!key_len) {
			idx->next[i] = idx->empty_head;
			idx->empty_head = i;
			if (flag == PATHSPEC_LITERAL_EXACT_WITH_SLASH)
				idx->has_empty_with_slash = 1;
			else
				idx->has_empty_no_slash = 1;
			continue;
		}

		final_hash = pathspec_literal_hash_finalize(
			pathspec_hash_buf(PATHSPEC_FNV_OFFSET,
					  item->match, key_len));
		slot = final_hash & idx->exact_mask;
		for (;; slot = (slot + 1) & idx->exact_mask) {
			struct pathspec_literal_entry *e = &idx->exact[slot];

			if (e->item_idx < 0) {
				e->hash = final_hash;
				e->key_len = (uint32_t)key_len;
				e->item_idx = i;
				e->flags = flag;
				idx->next[i] = -1;
				record_len_stats((uint32_t)key_len,
						 &idx->min_key_len,
						 &idx->max_key_len,
						 &idx->key_len_mask);
				break;
			}
			if (e->hash == final_hash &&
			    e->key_len == (uint32_t)key_len &&
			    !memcmp(pathspec->items[e->item_idx].match,
				    item->match, key_len)) {
				idx->next[i] = e->item_idx;
				e->item_idx = i;
				e->flags |= flag;
				break;
			}
		}
	}

	pathspec->literal_index = idx;
}

void parse_pathspec(struct pathspec *pathspec,
		    unsigned magic_mask, unsigned flags,
		    const char *prefix, const char **argv)
{
	struct pathspec_item *item;
	const char *entry = argv ? *argv : NULL;
	int i, n, prefixlen, nr_exclude = 0;

	memset(pathspec, 0, sizeof(*pathspec));

	if (flags & PATHSPEC_MAXDEPTH_VALID)
		pathspec->magic |= PATHSPEC_MAXDEPTH;

	/* No arguments, no prefix -> no pathspec */
	if (!entry && !prefix)
		return;

	if ((flags & PATHSPEC_PREFER_CWD) &&
	    (flags & PATHSPEC_PREFER_FULL))
		BUG("PATHSPEC_PREFER_CWD and PATHSPEC_PREFER_FULL are incompatible");

	if ((flags & PATHSPEC_NO_REPOSITORY) &&
	    (~magic_mask & (PATHSPEC_ATTR | PATHSPEC_FROMTOP)))
		BUG("PATHSPEC_NO_REPOSITORY is incompatible with PATHSPEC_ATTR and PATHSPEC_FROMTOP");

	/* No arguments with prefix -> prefix pathspec */
	if (!entry) {
		if (flags & PATHSPEC_PREFER_FULL)
			return;

		if (!(flags & PATHSPEC_PREFER_CWD))
			BUG("PATHSPEC_PREFER_CWD requires arguments");

		pathspec->items = CALLOC_ARRAY(item, 1);
		item->match = xstrdup(prefix);
		item->original = xstrdup(prefix);
		item->nowildcard_len = item->len = strlen(prefix);
		item->prefix = item->len;
		pathspec->nr = 1;
		return;
	}

	n = 0;
	while (argv[n]) {
		if (*argv[n] == '\0')
			die("empty string is not a valid pathspec. "
				  "please use . instead if you meant to match all paths");
		n++;
	}

	pathspec->nr = n;
	ALLOC_ARRAY(pathspec->items, n + 1);
	item = pathspec->items;
	prefixlen = prefix ? strlen(prefix) : 0;

	for (i = 0; i < n; i++) {
		entry = argv[i];

		init_pathspec_item(item + i, flags, prefix, prefixlen, entry);

		if (item[i].magic & PATHSPEC_EXCLUDE)
			nr_exclude++;
		if (item[i].magic & magic_mask)
			unsupported_magic(entry, item[i].magic & magic_mask);

		if ((flags & PATHSPEC_SYMLINK_LEADING_PATH) &&
		    has_symlink_leading_path(item[i].match, item[i].len)) {
			die(_("pathspec '%s' is beyond a symbolic link"), entry);
		}

		if (item[i].nowildcard_len < item[i].len)
			pathspec->has_wildcard = 1;
		pathspec->magic |= item[i].magic;
	}

	/*
	 * If everything is an exclude pattern, add one positive pattern
	 * that matches everything. We allocated an extra one for this.
	 */
	if (nr_exclude == n) {
		int plen = (!(flags & PATHSPEC_PREFER_CWD)) ? 0 : prefixlen;
		init_pathspec_item(item + n, 0, prefix, plen, ".");
		pathspec->nr++;
	}

	if (pathspec->magic & PATHSPEC_MAXDEPTH) {
		if (flags & PATHSPEC_KEEP_ORDER)
			BUG("PATHSPEC_MAXDEPTH_VALID and PATHSPEC_KEEP_ORDER are incompatible");
		QSORT(pathspec->items, pathspec->nr, pathspec_item_cmp);
	}

	pathspec_build_literal_index(pathspec);
}

void parse_pathspec_file(struct pathspec *pathspec, unsigned magic_mask,
			 unsigned flags, const char *prefix,
			 const char *file, int nul_term_line)
{
	struct strvec parsed_file = STRVEC_INIT;
	strbuf_getline_fn getline_fn = nul_term_line ? strbuf_getline_nul :
						       strbuf_getline;
	struct strbuf buf = STRBUF_INIT;
	struct strbuf unquoted = STRBUF_INIT;
	FILE *in;

	if (!strcmp(file, "-"))
		in = stdin;
	else
		in = xfopen(file, "r");

	while (getline_fn(&buf, in) != EOF) {
		if (!nul_term_line && buf.buf[0] == '"') {
			strbuf_reset(&unquoted);
			if (unquote_c_style(&unquoted, buf.buf, NULL))
				die(_("line is badly quoted: %s"), buf.buf);
			strbuf_swap(&buf, &unquoted);
		}
		strvec_push(&parsed_file, buf.buf);
		strbuf_reset(&buf);
	}

	strbuf_release(&unquoted);
	strbuf_release(&buf);
	if (in != stdin)
		fclose(in);

	parse_pathspec(pathspec, magic_mask, flags, prefix, parsed_file.v);
	strvec_clear(&parsed_file);
}

void copy_pathspec(struct pathspec *dst, const struct pathspec *src)
{
	int i, j;

	*dst = *src;
	dst->literal_index = NULL;
	DUP_ARRAY(dst->items, src->items, dst->nr);

	for (i = 0; i < dst->nr; i++) {
		struct pathspec_item *d = &dst->items[i];
		struct pathspec_item *s = &src->items[i];

		d->match = xstrdup(s->match);
		d->original = xstrdup(s->original);

		DUP_ARRAY(d->attr_match, s->attr_match, d->attr_match_nr);
		for (j = 0; j < d->attr_match_nr; j++) {
			const char *value = s->attr_match[j].value;
			d->attr_match[j].value = xstrdup_or_null(value);
		}

		d->attr_check = attr_check_dup(s->attr_check);
	}

	if (src->literal_index)
		dup_literal_pathspec_index(dst, src);
	else
		pathspec_build_literal_index(dst);
}

void clear_pathspec(struct pathspec *pathspec)
{
	int i, j;

	for (i = 0; i < pathspec->nr; i++) {
		free((void *)pathspec->items[i].match);
		free((void *)pathspec->items[i].original);

		for (j = 0; j < pathspec->items[i].attr_match_nr; j++)
			free(pathspec->items[i].attr_match[j].value);
		free(pathspec->items[i].attr_match);

		if (pathspec->items[i].attr_check)
			attr_check_free(pathspec->items[i].attr_check);
	}

	free_literal_pathspec_index(pathspec);
	FREE_AND_NULL(pathspec->items);
	pathspec->nr = 0;
}

int match_pathspec_attrs(struct index_state *istate,
			 const char *name, int namelen,
			 const struct pathspec_item *item)
{
	int i;
	char *to_free = NULL;

	if (name[namelen])
		name = to_free = xmemdupz(name, namelen);

	git_check_attr(istate, name, item->attr_check);

	free(to_free);

	for (i = 0; i < item->attr_match_nr; i++) {
		const char *value;
		int matched;
		enum attr_match_mode match_mode;

		value = item->attr_check->items[i].value;
		match_mode = item->attr_match[i].match_mode;

		if (ATTR_TRUE(value))
			matched = (match_mode == MATCH_SET);
		else if (ATTR_FALSE(value))
			matched = (match_mode == MATCH_UNSET);
		else if (ATTR_UNSET(value))
			matched = (match_mode == MATCH_UNSPECIFIED);
		else
			matched = (match_mode == MATCH_VALUE &&
				   !strcmp(item->attr_match[i].value, value));
		if (!matched)
			return 0;
	}

	return 1;
}

int pathspec_needs_expanded_index(struct index_state *istate,
				  const struct pathspec *pathspec)
{
	unsigned int pos;
	int i, res = 0;
	char *skip_worktree_seen = NULL;

	/*
	 * If index is not sparse, no index expansion is needed.
	 */
	if (!istate->sparse_index)
		return 0;

	/*
	 * When using a magic pathspec, assume for the sake of simplicity that
	 * the index needs to be expanded to match all matchable files.
	 */
	if (pathspec->magic)
		return 1;

	for (i = 0; i < pathspec->nr; i++) {
		struct pathspec_item item = pathspec->items[i];

		/*
		 * If the pathspec item has a wildcard, the index should be expanded
		 * if the pathspec has the possibility of matching a subset of entries inside
		 * of a sparse directory (but not the entire directory).
		 *
		 * If the pathspec item is a literal path, the index only needs to be expanded
		 * if a) the pathspec isn't in the sparse checkout cone (to make sure we don't
		 * expand for in-cone files) and b) it doesn't match any sparse directories
		 * (since we can reset whole sparse directories without expanding them).
		 */
		if (item.nowildcard_len < item.len) {
			/*
			 * Special case: if the pattern is a path inside the cone
			 * followed by only wildcards, the pattern cannot match
			 * partial sparse directories, so we know we don't need to
			 * expand the index.
			 *
			 * Examples:
			 * - in-cone/foo***: doesn't need expanded index
			 * - not-in-cone/bar*: may need expanded index
			 * - **.c: may need expanded index
			 */
			if (strspn(item.match + item.nowildcard_len, "*") ==
				    (unsigned int)(item.len - item.nowildcard_len) &&
			    path_in_cone_mode_sparse_checkout(item.match, istate))
				continue;

			for (pos = 0; pos < istate->cache_nr; pos++) {
				struct cache_entry *ce = istate->cache[pos];

				if (!S_ISSPARSEDIR(ce->ce_mode))
					continue;

				/*
				 * If the pre-wildcard length is longer than the sparse
				 * directory name and the sparse directory is the first
				 * component of the pathspec, need to expand the index.
				 */
				if ((unsigned int)item.nowildcard_len >
					    ce_namelen(ce) &&
				    !strncmp(item.match, ce->name,
					     ce_namelen(ce))) {
					res = 1;
					break;
				}

				/*
				 * If the pre-wildcard length is shorter than the sparse
				 * directory and the pathspec does not match the whole
				 * directory, need to expand the index.
				 */
				if (!strncmp(item.match, ce->name, item.nowildcard_len) &&
				    wildmatch(item.match, ce->name, 0)) {
					res = 1;
					break;
				}
			}
		} else if (!path_in_cone_mode_sparse_checkout(item.match, istate) &&
			   !matches_skip_worktree(pathspec, i, &skip_worktree_seen))
			res = 1;

		if (res > 0)
			break;
	}

	free(skip_worktree_seen);
	return res;
}
