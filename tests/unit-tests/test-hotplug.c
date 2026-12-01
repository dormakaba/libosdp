/*
 * Copyright (c) 2025-2026 Siddharth Chandrasekaran <sidcha@osdp.dev>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fcntl.h>

#include <osdp.h>
#include "test.h"

/* PD enabled/disabled states */
#define PD_STATE_DISABLED  false
#define PD_STATE_ENABLED   true

/* Test context for hot-plug tests */
struct test_hotplug_ctx {
	osdp_t *cp_ctx;
	osdp_t *pd_ctx;
	int cp_runner;
	int pd_runner;
};

static struct test_hotplug_ctx g_test_ctx = {0};

static bool wait_for_pd_online(int timeout_sec);

static int setup_test_environment(struct test *t)
{
	printf(SUB_1 "setting up OSDP devices\n");

	if (test_setup_devices(t, &g_test_ctx.cp_ctx, &g_test_ctx.pd_ctx)) {
		printf(SUB_1 "Failed to setup devices!\n");
		return -1;
	}

	printf(SUB_1 "starting async runners\n");

	g_test_ctx.cp_runner = async_runner_start(g_test_ctx.cp_ctx, osdp_cp_refresh);
	g_test_ctx.pd_runner = async_runner_start(g_test_ctx.pd_ctx, osdp_pd_refresh);

	if (g_test_ctx.cp_runner < 0 || g_test_ctx.pd_runner < 0) {
		printf(SUB_1 "Failed to created CP/PD runners\n");
		if (g_test_ctx.cp_runner >= 0)
			async_runner_stop(g_test_ctx.cp_runner);
		if (g_test_ctx.pd_runner >= 0)
			async_runner_stop(g_test_ctx.pd_runner);
		osdp_cp_teardown(g_test_ctx.cp_ctx);
		osdp_pd_teardown(g_test_ctx.pd_ctx);
		memset(&g_test_ctx, 0, sizeof(g_test_ctx));
		return -1;
	}

	if (!wait_for_pd_online(10)) {
		printf(SUB_1 "PD failed to come online\n");
		async_runner_stop(g_test_ctx.cp_runner);
		async_runner_stop(g_test_ctx.pd_runner);
		osdp_cp_teardown(g_test_ctx.cp_ctx);
		osdp_pd_teardown(g_test_ctx.pd_ctx);
		memset(&g_test_ctx, 0, sizeof(g_test_ctx));
		return -1;
	}

	return 0;
}

static void teardown_test_environment()
{
	printf(SUB_1 "tearing down test environment\n");

	async_runner_stop(g_test_ctx.cp_runner);
	async_runner_stop(g_test_ctx.pd_runner);

	osdp_cp_teardown(g_test_ctx.cp_ctx);
	osdp_pd_teardown(g_test_ctx.pd_ctx);

	memset(&g_test_ctx, 0, sizeof(g_test_ctx));
}

static bool pd_is_online(void)
{
	uint8_t status_mask = 0;

	osdp_get_status_mask(g_test_ctx.cp_ctx, &status_mask);
	return (status_mask & 0x01) != 0;
}

static bool pd_enabled_is(void *arg)
{
	return osdp_cp_is_pd_enabled(g_test_ctx.cp_ctx, 0) == *(bool *)arg;
}

static bool wait_for_pd_state(bool expected_state, int timeout_sec)
{
	return test_wait_until(pd_enabled_is, &expected_state,
			       timeout_sec * 1000);
}

static bool pd_is_enabled_and_online(void *arg)
{
	ARG_UNUSED(arg);
	return osdp_cp_is_pd_enabled(g_test_ctx.cp_ctx, 0) && pd_is_online();
}

static bool wait_for_pd_online(int timeout_sec)
{
	return test_wait_until(pd_is_enabled_and_online, NULL,
			       timeout_sec * 1000);
}

/* A disabled PD takes no commands; once re-enabled it is back online. */
static bool test_pd_command_blocking()
{
	struct osdp_cmd cmd = {
		.id = OSDP_CMD_BUZZER,
		.buzzer = {
			.control_code = 1,
			.on_count = 10,
			.off_count = 10,
			.rep_count = 1,
		},
	};

	printf(SUB_2 "testing command blocking on disabled PD\n");

	if (osdp_cp_disable_pd(g_test_ctx.cp_ctx, 0) != 0 ||
	    !wait_for_pd_state(PD_STATE_DISABLED, 3)) {
		printf(SUB_2 "PD did not disable\n");
		return false;
	}
	if (test_submit_command(g_test_ctx.cp_ctx, 0, &cmd)) {
		printf(SUB_2 "Command should fail on disabled PD\n");
		return false;
	}
	if (osdp_cp_enable_pd(g_test_ctx.cp_ctx, 0) != 0 ||
	    !wait_for_pd_online(5)) {
		printf(SUB_2 "PD did not come back online\n");
		return false;
	}
	return true;
}

/*
 * Disable and enable each take effect once the CP's state machine gets to
 * them; a disabled PD reads as offline, and a repeat of either call, or one
 * on a PD index that does not exist, is refused.
 */
static bool test_pd_disable_enable()
{
	printf(SUB_2 "testing PD disable/enable\n");

	if (!wait_for_pd_online(5)) {
		printf(SUB_2 "PD not online at the start\n");
		return false;
	}

	if (osdp_cp_disable_pd(g_test_ctx.cp_ctx, 0) != 0) {
		printf(SUB_2 "First disable failed\n");
		return false;
	}
	if (!wait_for_pd_state(PD_STATE_DISABLED, 3)) {
		printf(SUB_2 "PD didn't reach disabled state within timeout\n");
		return false;
	}
	if (pd_is_online()) {
		printf(SUB_2 "Disabled PD is still online in status mask\n");
		return false;
	}
	if (osdp_cp_disable_pd(g_test_ctx.cp_ctx, 0) == 0) {
		printf(SUB_2 "Disabling already disabled PD should return error\n");
		return false;
	}

	if (osdp_cp_enable_pd(g_test_ctx.cp_ctx, 0) != 0) {
		printf(SUB_2 "Enable failed\n");
		return false;
	}
	if (!wait_for_pd_state(PD_STATE_ENABLED, 3)) {
		printf(SUB_2 "PD didn't reach enabled state within timeout\n");
		return false;
	}
	if (osdp_cp_enable_pd(g_test_ctx.cp_ctx, 0) == 0) {
		printf(SUB_2 "Enabling already enabled PD should return error\n");
		return false;
	}
	if (!wait_for_pd_online(5)) {
		printf(SUB_2 "re-enabled PD did not come back online\n");
		return false;
	}

	/* Test invalid PD index */
	if (osdp_cp_disable_pd(g_test_ctx.cp_ctx, 99) == 0) {
		printf(SUB_2 "Invalid PD index should fail\n");
		return false;
	}

	if (osdp_cp_enable_pd(g_test_ctx.cp_ctx, 99) == 0) {
		printf(SUB_2 "Invalid PD index should fail\n");
		return false;
	}

	if (osdp_cp_is_pd_enabled(g_test_ctx.cp_ctx, 99) ||
	    osdp_cp_is_pd_enabled(g_test_ctx.cp_ctx, -1)) {
		printf(SUB_2 "Invalid PD index reported as enabled\n");
		return false;
	}

	return true;
}

#ifndef OPT_OSDP_STATIC
/*
 * v4.0.0-custom: PDs can be added after the first refresh too. A refreshed CP
 * takes a second PD, which gets the next index and a usable file-ops slot.
 */
static bool test_add_pd_after_first_refresh(struct test *t)
{
	osdp_pd_info_t first = {
		.baud_rate = 9600,
		.address = 101,
	};
	osdp_pd_info_t second = {
		.baud_rate = 9600,
		.address = 102,
	};
	struct osdp_file_ops ops = { 0 };
	osdp_t *cp, *harness_cp, *harness_pd;
	bool result = false;

	printf(SUB_2 "testing add_pd after the first refresh\n");

	if (test_setup_devices(t, &harness_cp, &harness_pd)) {
		printf(SUB_2 "Failed to setup devices!\n");
		return false;
	}
	/* Refreshed once only, with nothing on the other end; it can borrow
	 * the harness channel. */
	cp = osdp_cp_setup(&TO_OSDP(harness_cp)->channel, 0, NULL);
	if (cp == NULL) {
		printf(SUB_2 "cp setup failed\n");
		goto out_harness;
	}
	if (osdp_cp_add_pd(cp, 1, &first) != 0) {
		printf(SUB_2 "add_pd refused before the first refresh\n");
		goto out;
	}
	osdp_cp_refresh(cp);
	if (osdp_cp_add_pd(cp, 1, &second) != 0) {
		printf(SUB_2 "add_pd refused after the first refresh\n");
		goto out;
	}
	if (TO_OSDP(cp)->_num_pd != 2 || TO_OSDP(cp)->pd[1].address != 102 ||
	    TO_OSDP(cp)->pd[1].idx != 1) {
		printf(SUB_2 "PD list not as expected after add\n");
		goto out;
	}
	if (osdp_file_register_ops(cp, 1, &ops) != 0) {
		printf(SUB_2 "file ops refused for a runtime-added PD\n");
		goto out;
	}
	osdp_cp_refresh(cp);
	result = true;
out:
	osdp_cp_teardown(cp);
out_harness:
	osdp_cp_teardown(harness_cp);
	osdp_pd_teardown(harness_pd);
	return result;
}

/*
 * osdp_cp_remove_pd() argument checks and removal down to zero PDs and back,
 * with no traffic involved.
 */
static bool test_remove_pd_basic(struct test *t)
{
	osdp_pd_info_t info[3] = {
		{ .baud_rate = 9600, .address = 101 },
		{ .baud_rate = 9600, .address = 102 },
		{ .baud_rate = 9600, .address = 103 },
	};
	osdp_t *cp, *harness_cp, *harness_pd;
	struct osdp *c;
	bool result = false;

	printf(SUB_2 "testing remove_pd bookkeeping\n");

	if (test_setup_devices(t, &harness_cp, &harness_pd)) {
		printf(SUB_2 "Failed to setup devices!\n");
		return false;
	}
	cp = osdp_cp_setup(&TO_OSDP(harness_cp)->channel, 3, info);
	if (cp == NULL) {
		printf(SUB_2 "cp setup failed\n");
		goto out_harness;
	}
	c = TO_OSDP(cp);
	osdp_cp_refresh(cp);

	if (osdp_cp_remove_pd(cp, 3) != -1 || osdp_cp_remove_pd(cp, -1) != -1) {
		printf(SUB_2 "invalid index accepted\n");
		goto out;
	}
	/* Middle: 101, 103 remain and are renumbered */
	if (osdp_cp_remove_pd(cp, 1) != 0 || c->_num_pd != 2 ||
	    c->pd[0].address != 101 || c->pd[1].address != 103 ||
	    c->pd[0].idx != 0 || c->pd[1].idx != 1) {
		printf(SUB_2 "remove of the middle PD left a bad list\n");
		goto out;
	}
	osdp_cp_refresh(cp);
	/* First, then last: down to zero PDs */
	if (osdp_cp_remove_pd(cp, 0) != 0 || c->_num_pd != 1 ||
	    c->pd[0].address != 103 || c->pd[0].idx != 0) {
		printf(SUB_2 "remove of the first PD left a bad list\n");
		goto out;
	}
	osdp_cp_refresh(cp);
	if (osdp_cp_remove_pd(cp, 0) != 0 || c->_num_pd != 0 ||
	    c->pd != NULL || c->_current_pd != NULL) {
		printf(SUB_2 "remove of the last PD left a bad context\n");
		goto out;
	}
	osdp_cp_refresh(cp); /* must be a no-op with no PDs */
	if (osdp_cp_remove_pd(cp, 0) != -1) {
		printf(SUB_2 "remove on an empty CP accepted\n");
		goto out;
	}
	/* And grow again from empty */
	if (osdp_cp_add_pd(cp, 1, &info[1]) != 0 || c->_num_pd != 1 ||
	    c->pd[0].address != 102) {
		printf(SUB_2 "add_pd after removing every PD failed\n");
		goto out;
	}
	osdp_cp_refresh(cp);
	result = true;
out:
	osdp_cp_teardown(cp);
out_harness:
	osdp_cp_teardown(harness_cp);
	osdp_pd_teardown(harness_pd);
	return result;
}

static struct test_completion g_remove_compl;

/*
 * Commands queued for a PD that is removed complete ABORTED, so the app gets
 * its memory back; nothing is left outstanding.
 */
static bool test_remove_pd_aborts_queued_commands(struct test *t)
{
	osdp_pd_info_t info[2] = {
		{ .baud_rate = 9600, .address = 101 },
		{ .baud_rate = 9600, .address = 102 },
	};
	struct osdp_cmd cmd = {
		.id = OSDP_CMD_BUZZER,
		.buzzer = {
			.control_code = 1,
			.on_count = 10,
			.off_count = 10,
			.rep_count = 1,
		},
	};
	osdp_t *cp, *harness_cp, *harness_pd;
	struct osdp_cmd *pooled[3];
	struct osdp_pd *pd;
	int i, before;
	bool result = false;

	printf(SUB_2 "testing remove_pd aborts queued commands\n");

	if (test_setup_devices(t, &harness_cp, &harness_pd)) {
		printf(SUB_2 "Failed to setup devices!\n");
		return false;
	}
	cp = osdp_cp_setup(&TO_OSDP(harness_cp)->channel, 2, info);
	if (cp == NULL) {
		printf(SUB_2 "cp setup failed\n");
		goto out_harness;
	}
	test_completion_reset(&g_remove_compl);
	osdp_cp_set_command_completion_callback(cp, test_cmd_completion_cb,
						&g_remove_compl);
	before = test_alloc_outstanding();

	/*
	 * Nothing answers on this channel, so the PD never comes online and
	 * submit would refuse. Queue directly, the way submit would, to see
	 * what remove does with the queue.
	 */
	pd = &TO_OSDP(cp)->pd[1];
	for (i = 0; i < 3; i++) {
		pooled[i] = test_cmd_dup(&cmd);
		if (pooled[i] == NULL) {
			printf(SUB_2 "cmd pool exhausted\n");
			goto out;
		}
		queue_enqueue(&pd->cmd_queue,
			      (queue_node_t *)&pooled[i]->_node);
	}

	if (osdp_cp_remove_pd(cp, 1) != 0) {
		printf(SUB_2 "remove_pd failed\n");
		goto out;
	}
	if (test_completion_count(&g_remove_compl) != 3 ||
	    test_completion_status(&g_remove_compl) != OSDP_COMPLETION_ABORTED ||
	    test_completion_id(&g_remove_compl) != OSDP_CMD_BUZZER) {
		printf(SUB_2 "completions: count %d status %d id %d\n",
		       test_completion_count(&g_remove_compl),
		       test_completion_status(&g_remove_compl),
		       test_completion_id(&g_remove_compl));
		goto out;
	}
	if (test_alloc_outstanding() != before) {
		printf(SUB_2 "%d commands not returned\n",
		       test_alloc_outstanding() - before);
		goto out;
	}
	result = true;
out:
	osdp_cp_teardown(cp);
out_harness:
	osdp_cp_teardown(harness_cp);
	osdp_pd_teardown(harness_pd);
	return result;
}

/*
 * Live link: a real PD at 101 keeps working while phantom PDs are added in
 * front of and behind it and then removed again, all with refresh running.
 */
static bool test_add_remove_pd_with_live_link(struct test *t)
{
	osdp_pd_info_t ghost_a = { .baud_rate = 9600, .address = 110 };
	osdp_pd_info_t ghost_b = { .baud_rate = 9600, .address = 111 };
	osdp_t *cp, *pd;
	int cp_runner = -1, pd_runner = -1;
	bool result = false;
	struct osdp_cmd cmd = {
		.id = OSDP_CMD_BUZZER,
		.buzzer = {
			.control_code = 1,
			.on_count = 10,
			.off_count = 10,
			.rep_count = 1,
		},
	};

	printf(SUB_2 "testing add/remove with a live link\n");

	if (test_setup_devices(t, &cp, &pd)) {
		printf(SUB_2 "Failed to setup devices!\n");
		return false;
	}
	cp_runner = async_runner_start(cp, osdp_cp_refresh);
	pd_runner = async_runner_start(pd, osdp_pd_refresh);
	if (cp_runner < 0 || pd_runner < 0) {
		printf(SUB_2 "Failed to start runners\n");
		goto out;
	}
	if (!test_wait_for_online(cp, 0, 10)) {
		printf(SUB_2 "PD did not come online\n");
		goto out;
	}

	/* Add one behind the live PD while it is being polled */
	if (osdp_cp_add_pd(cp, 1, &ghost_a) != 0) {
		printf(SUB_2 "runtime add_pd failed\n");
		goto out;
	}
	if (!test_submit_command(cp, 0, &cmd)) {
		printf(SUB_2 "submit to live PD failed after add\n");
		goto out;
	}
	usleep(500 * 1000);
	if (!test_wait_for_online(cp, 0, 5)) {
		printf(SUB_2 "live PD dropped after add\n");
		goto out;
	}

	/* Add a second ghost, then remove the ghosts one by one; the live PD
	 * keeps index 0 throughout. */
	if (osdp_cp_add_pd(cp, 1, &ghost_b) != 0) {
		printf(SUB_2 "second runtime add_pd failed\n");
		goto out;
	}
	if (osdp_cp_remove_pd(cp, 1) != 0 ||
	    TEST_LOCKED_READ(TO_OSDP(cp)->pd[1].address) != 111) {
		printf(SUB_2 "remove of ghost A failed\n");
		goto out;
	}
	if (!test_submit_command(cp, 0, &cmd)) {
		printf(SUB_2 "submit to live PD failed after remove\n");
		goto out;
	}
	if (osdp_cp_remove_pd(cp, 1) != 0 ||
	    TEST_LOCKED_READ(TO_OSDP(cp)->_num_pd) != 1) {
		printf(SUB_2 "remove of ghost B failed\n");
		goto out;
	}
	usleep(500 * 1000);
	if (!test_wait_for_online(cp, 0, 5)) {
		printf(SUB_2 "live PD dropped after remove\n");
		goto out;
	}

	/* Remove the live PD itself, then add it back: it comes online again */
	if (osdp_cp_remove_pd(cp, 0) != 0) {
		printf(SUB_2 "remove of the live PD failed\n");
		goto out;
	}
	{
		uint8_t scbk[16];
		osdp_pd_info_t again = {
			.baud_rate = 9600,
			.address = 101,
			.scbk = scbk,
		};

		test_api_lock();
		memcpy(scbk, TO_OSDP(pd)->pd->sc.scbk, sizeof(scbk));
		test_api_unlock();
		if (osdp_cp_add_pd(cp, 1, &again) != 0) {
			printf(SUB_2 "re-add of the live PD failed\n");
			goto out;
		}
	}
	if (!test_wait_for_online(cp, 0, 10)) {
		printf(SUB_2 "re-added PD did not come back online\n");
		goto out;
	}
	result = true;
out:
	if (cp_runner >= 0)
		async_runner_stop(cp_runner);
	if (pd_runner >= 0)
		async_runner_stop(pd_runner);
	osdp_cp_teardown(cp);
	osdp_pd_teardown(pd);
	return result;
}

#endif /* OPT_OSDP_STATIC */

#ifndef OPT_OSDP_LOG_MINIMAL
struct reshape_reenter {
	osdp_t *cp;
	bool armed;
	int add_pd_rc;
};

static struct reshape_reenter g_reshape;

static void reshape_try_add_pd(void)
{
	osdp_pd_info_t extra = {
		.baud_rate = 9600,
		.address = 103,
	};

	if (!g_reshape.armed) {
		return;
	}
	g_reshape.armed = false;
	g_reshape.add_pd_rc = osdp_cp_add_pd(g_reshape.cp, 1, &extra);
}

static void reshape_log_cb(int pd, int log_level, const char *msg,
			   const char *file, unsigned long line)
{
	ARG_UNUSED(pd);
	ARG_UNUSED(log_level);
	ARG_UNUSED(msg);
	ARG_UNUSED(file);
	ARG_UNUSED(line);
	reshape_try_add_pd();
}

/*
 * Adding a PD without an SCBK logs a warning while the new PD array is
 * still being built; growing it again from the log callback would free
 * the array the outer call is filling in.
 */
static bool test_add_pd_from_add_pd_log_is_refused(struct test *t)
{
	uint8_t scbk[16] = { 0 };
	osdp_pd_info_t first = {
		.baud_rate = 9600,
		.address = 101,
		.scbk = scbk,
	};
	osdp_pd_info_t plain = {
		.baud_rate = 9600,
		.address = 102,
	};
	osdp_t *cp, *harness_cp, *harness_pd;
	bool result = false;

	printf(SUB_2 "testing add_pd from the log callback\n");

	if (test_setup_devices(t, &harness_cp, &harness_pd)) {
		printf(SUB_2 "Failed to setup devices!\n");
		return false;
	}
	/* The log callback is picked up at setup. This CP is never refreshed,
	 * so it can borrow the harness channel. */
	osdp_set_log_callback(reshape_log_cb);
	cp = osdp_cp_setup(&TO_OSDP(harness_cp)->channel, 1, &first);
	osdp_logger_init("osdp", t->loglevel, NULL);
	if (cp == NULL) {
		printf(SUB_2 "cp setup failed\n");
		goto out_harness;
	}
	g_reshape.cp = cp;
	g_reshape.armed = true;
	g_reshape.add_pd_rc = 1;
	if (osdp_cp_add_pd(cp, 1, &plain)) {
		printf(SUB_2 "add_pd failed\n");
		goto out;
	}
	if (g_reshape.armed || g_reshape.add_pd_rc != -1) {
		printf(SUB_2 "add_pd from log: armed %d, rc %d, want -1\n",
		       g_reshape.armed, g_reshape.add_pd_rc);
		goto out;
	}
	result = true;
out:
	g_reshape.armed = false;
	osdp_cp_teardown(cp);
out_harness:
	osdp_cp_teardown(harness_cp);
	osdp_pd_teardown(harness_pd);
	return result;
}
#endif /* OPT_OSDP_LOG_MINIMAL */

void run_hotplug_tests(struct test *t)
{
	printf("\nBegin Hot-Plug Tests\n");

	/* Setup test environment once */
	if (setup_test_environment(t) != 0) {
		printf(SUB_1 "Failed to setup test environment\n");
		TEST_REPORT(t, false);
		return;
	}

	printf(SUB_1 "running hot-plug tests\n");

	TEST_CASE(t, "pd_disable_enable", test_pd_disable_enable());
	TEST_CASE(t, "pd_command_blocking", test_pd_command_blocking());

	/* Teardown test environment */
	teardown_test_environment();

#ifndef OPT_OSDP_STATIC
	/* v4.0.0-custom runtime add/remove. Not in the static lane: remove is
	 * unsupported there, and these fixtures set up a second CP, which
	 * shares (and wipes) the harness CP's single static context. */
	TEST_CASE(t, "add_pd_after_first_refresh",
		  test_add_pd_after_first_refresh(t));
	TEST_CASE(t, "remove_pd_basic", test_remove_pd_basic(t));
	TEST_CASE(t, "remove_pd_aborts_queued_commands",
		  test_remove_pd_aborts_queued_commands(t));
	TEST_CASE(t, "add_remove_pd_with_live_link",
		  test_add_remove_pd_with_live_link(t));
#endif
#ifndef OPT_OSDP_LOG_MINIMAL
	TEST_CASE(t, "add_pd_from_add_pd_log_is_refused",
		  test_add_pd_from_add_pd_log_is_refused(t));
#endif
}