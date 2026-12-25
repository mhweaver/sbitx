#include "test_assert.h"
#include "mocks/mock_hal.h"
#include "mocks/mock_sdr_ui.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "modem_ft8.h"
#include "sdr.h"
#include "sdr_ui.h"

typedef struct {
	char line[200];
	int len;
	text_span_semantic spans[MAX_CONSOLE_LINE_STYLES];
} mock_ft8_line_t;

/* Construct a pre-tokenized FT8 decode line matching modem_ft8.c's span format */
static void make_ft8_line(mock_ft8_line_t *out, const char *hhmmss, const char *snr,
                          const char *pitch, const char *callee, const char *caller,
                          const char *extra, sbitx_style extra_sem)
{
	memset(out, 0, sizeof(*out));
	int pos = 0;
	int s = 1; /* spans[0] covers whole line */

	#define APPEND_TOK(txt, style) do { \
		int _start = pos; \
		int _l = (int)strlen(txt); \
		memcpy(out->line + pos, (txt), (size_t)_l); \
		pos += _l; \
		if ((style) != STYLE_LOG && s < MAX_CONSOLE_LINE_STYLES) { \
			out->spans[s].start_column = (uint16_t)_start; \
			out->spans[s].length = (uint8_t)_l; \
			out->spans[s].semantic = (uint8_t)(style); \
			s++; \
		} \
		out->line[pos++] = ' '; \
	} while (0)

	APPEND_TOK(hhmmss, STYLE_TIME);
	APPEND_TOK(snr, STYLE_SNR);
	APPEND_TOK("0.1", STYLE_LOG);
	APPEND_TOK(pitch, STYLE_FREQ);
	APPEND_TOK("~", STYLE_LOG);
	if (callee && callee[0]) {
		sbitx_style cs = !strcmp(callee, field_str("MYCALLSIGN")) ? STYLE_MYCALL : STYLE_CALLEE;
		if (!strcmp(callee, "CQ"))
			APPEND_TOK("CQ", STYLE_LOG);
		else
			APPEND_TOK(callee, cs);
	}
	APPEND_TOK(caller, STYLE_CALLER);
	if (extra && extra[0]) {
		APPEND_TOK(extra, extra_sem);
	}

	#undef APPEND_TOK

	if (pos > 0 && out->line[pos - 1] == ' ')
		pos--;
	out->line[pos] = '\0';
	out->len = pos;
	out->spans[0].start_column = 0;
	out->spans[0].length = (uint8_t)pos;
	out->spans[0].semantic = STYLE_FT8_RX;
}

static void reset_ftx_test_env(void)
{
	mock_hal_reset();
	mock_ui_reset();
	ft8_abort(true);
	ftx_queue_clear();
	field_set("MODE", "FT8");
	field_set("MYCALLSIGN", "K7TEST");
	field_set("MYGRID", "DN70AA");
	field_set("FTX_AUTO", "ANS");
	field_set("FTX_CLICK_BEHAVIOR", "ENQUEUE");
	field_set("FTX_QUEUE_MAX", "8");
	field_set("FTX_QUEUE_FULL", "REJECT");
	field_set("FTX_REPEAT", "3");
}

static int test_slot_timing_guards(void)
{
	reset_ftx_test_env();

	/* FT8: 15000 ms slot, 12640 ms message, 500 ms guard -> cutoff ~1860 ms */
	ASSERT_TRUE(ftx_slot_has_room(0, false));
	ASSERT_TRUE(ftx_slot_has_room(1500, false));
	ASSERT_FALSE(ftx_slot_has_room(2500, false));
	ASSERT_FALSE(ftx_slot_has_room(8000, false));

	/* FT4: 7500 ms slot, 5040 ms message, 500 ms guard -> cutoff ~1960 ms */
	ASSERT_TRUE(ftx_slot_has_room(0, true));
	ASSERT_TRUE(ftx_slot_has_room(1800, true));
	ASSERT_FALSE(ftx_slot_has_room(2500, true));

	return 0;
}

static int test_enqueue_preserves_active_qso_and_slot_parity(void)
{
	reset_ftx_test_env();

	mock_ft8_line_t cq_w1aw, cq_k2bbb, cq_n3ccc;
	/* W1AW sends CQ in EVEN slot (00s) -> our reply must be ODD (tx1st=false) */
	make_ft8_line(&cq_w1aw, "120000", "-05", "1420", "CQ", "W1AW", "FN31", STYLE_GRID);
	ftx_call_or_continue(cq_w1aw.line, cq_w1aw.len, cq_w1aw.spans, true);

	ASSERT_EQ_STR("W1AW", field_str("CALL"));
	ASSERT_EQ_STR("FN31", field_str("EXCH"));
	ASSERT_EQ_STR("W1AW K7TEST DN70", ftx_tx_text_for_test());
	bool parity_for_w1aw = ftx_tx1st_for_test();
	ASSERT_FALSE(parity_for_w1aw);

	/* Click K2BBB (ODD slot 15s) and N3CCC (ODD slot 15s) while working W1AW:
	 * Both must queue without hijacking CALL or flipping ftx_tx1st! */
	make_ft8_line(&cq_k2bbb, "120015", "-10", "1600", "CQ", "K2BBB", "EM12", STYLE_GRID);
	make_ft8_line(&cq_n3ccc, "120015", "-12", "1800", "CQ", "N3CCC", "CN87", STYLE_GRID);

	ftx_call_or_continue(cq_k2bbb.line, cq_k2bbb.len, cq_k2bbb.spans, true);
	ftx_call_or_continue(cq_n3ccc.line, cq_n3ccc.len, cq_n3ccc.spans, true);

	ASSERT_EQ_STR("W1AW", field_str("CALL"));
	ASSERT_EQ_INT(parity_for_w1aw, ftx_tx1st_for_test());
	ASSERT_EQ_INT(2, ftx_queue_count());
	ASSERT_EQ_STR("K2BBB", ftx_queue_callsign_at(0));
	ASSERT_EQ_STR("N3CCC", ftx_queue_callsign_at(1));

	/* Duplicate click on K2BBB merges rather than duplicating */
	ftx_call_or_continue(cq_k2bbb.line, cq_k2bbb.len, cq_k2bbb.spans, true);
	ASSERT_EQ_INT(2, ftx_queue_count());

	/* Remove rank 0 -> N3CCC becomes rank 0 */
	ASSERT_TRUE(ftx_queue_remove_at(0));
	ASSERT_EQ_INT(1, ftx_queue_count());
	ASSERT_EQ_STR("N3CCC", ftx_queue_callsign_at(0));
	ASSERT_FALSE(ftx_queue_remove_at(5));

	return 0;
}

static int test_full_qso_sequence_adif_log_and_dequeue(void)
{
	reset_ftx_test_env();

	mock_ft8_line_t l_cq, l_queued, l_rpt, l_rr73;
	make_ft8_line(&l_cq, "120000", "-06", "1500", "CQ", "W1AW", "FN31", STYLE_GRID);
	ftx_call_or_continue(l_cq.line, l_cq.len, l_cq.spans, true);
	ASSERT_EQ_STR("W1AW K7TEST DN70", ftx_tx_text_for_test());

	/* Queue K2BBB while W1AW is active */
	make_ft8_line(&l_queued, "120015", "-09", "1700", "K7TEST", "K2BBB", "EM12", STYLE_GRID);
	ftx_call_or_continue(l_queued.line, l_queued.len, l_queued.spans, false);
	ASSERT_EQ_INT(1, ftx_queue_count());

	/* W1AW sends us signal report -08 -> we must reply with roger-report R-06 */
	make_ft8_line(&l_rpt, "120030", "-06", "1500", "K7TEST", "W1AW", "-08", STYLE_RST);
	ftx_call_or_continue(l_rpt.line, l_rpt.len, l_rpt.spans, false);
	ASSERT_EQ_STR("-08", field_str("RECV"));
	ASSERT_EQ_STR("W1AW K7TEST R-06", ftx_tx_text_for_test());

	/* W1AW sends RR73 -> we send closing 73 and log QSO */
	make_ft8_line(&l_rr73, "120100", "-04", "1500", "K7TEST", "W1AW", "RR73", STYLE_LOG);
	ftx_call_or_continue(l_rr73.line, l_rr73.len, l_rr73.spans, false);
	ASSERT_EQ_STR("W1AW K7TEST 73", ftx_tx_text_for_test());
	ASSERT_EQ_INT(1, mock_ui_enter_qso_count());
	ASSERT_EQ_INT(1, mock_ui_qso_count());

	const mock_qso_record_t *q = mock_ui_qso_at(0);
	ASSERT_TRUE(q != NULL);
	ASSERT_EQ_STR("W1AW", q->callsign);
	ASSERT_EQ_STR("FN31", q->exch_recv);
	ASSERT_EQ_STR("-08", q->rst_recv);
	ASSERT_TRUE(strstr(q->adif, "<CALL:4>W1AW") != NULL);
	ASSERT_TRUE(strstr(q->adif, "<GRIDSQUARE:4>FN31") != NULL);
	ASSERT_TRUE(strstr(q->adif, "<MODE:3>FT8") != NULL);
	ASSERT_TRUE(strstr(q->adif, "<EOR>") != NULL);

	/* Terminal QSO transition: wipes fields and auto-dequeues K2BBB (already engaged + grid known -> sends report!) */
	ftx_end_qso();
	ASSERT_EQ_INT(0, ftx_queue_count());
	ASSERT_EQ_STR("K2BBB", field_str("CALL"));
	ASSERT_EQ_STR("EM12", field_str("EXCH"));
	ASSERT_EQ_STR("K2BBB K7TEST -09", ftx_tx_text_for_test());

	return 0;
}

static int test_queue_policies_switch_and_queueable_cq(void)
{
	reset_ftx_test_env();
	field_set("FTX_QUEUE_MAX", "2");

	mock_ft8_line_t l1, l2, l3, l4;
	make_ft8_line(&l1, "120000", "-05", "1400", "CQ", "AA1AA", "FN31", STYLE_GRID);
	make_ft8_line(&l2, "120000", "-07", "1500", "CQ", "BB2BB", "EM12", STYLE_GRID);
	make_ft8_line(&l3, "120000", "-09", "1600", "CQ", "CC3CC", "CN87", STYLE_GRID);
	make_ft8_line(&l4, "120000", "-11", "1700", "CQ", "DD4DD", "DM79", STYLE_GRID);

	/* Start AA1AA, queue BB2BB (pri=5) & CC3CC (pri=20) */
	ftx_call_or_continue(l1.line, l1.len, l1.spans, true);
	mock_ui_set_ftx_priority(5);
	ftx_call_or_continue(l2.line, l2.len, l2.spans, true);
	mock_ui_set_ftx_priority(20);
	ftx_call_or_continue(l3.line, l3.len, l3.spans, true);
	ASSERT_EQ_INT(2, ftx_queue_count());

	/* REJECT policy rejects DD4DD when queue full */
	field_set("FTX_QUEUE_FULL", "REJECT");
	ftx_call_or_continue(l4.line, l4.len, l4.spans, true);
	ASSERT_EQ_INT(2, ftx_queue_count());
	ASSERT_EQ_STR("BB2BB", ftx_queue_callsign_at(0));
	ASSERT_EQ_STR("CC3CC", ftx_queue_callsign_at(1));

	/* DROP_LOWEST_PRI evicts BB2BB (pri=5) in favor of DD4DD (pri=15) */
	field_set("FTX_QUEUE_FULL", "DROP_LOWEST_PRI");
	mock_ui_set_ftx_priority(15);
	ftx_call_or_continue(l4.line, l4.len, l4.spans, true);
	ASSERT_EQ_INT(2, ftx_queue_count());
	ASSERT_EQ_STR("CC3CC", ftx_queue_callsign_at(0));
	ASSERT_EQ_STR("DD4DD", ftx_queue_callsign_at(1));

	/* Queueable CQ while busy joins queue instead of hijacking */
	field_set("FTX_QUEUE_MAX", "4");
	ftx_request_cq("CQ K7TEST DN70");
	ASSERT_EQ_STR("AA1AA", field_str("CALL"));
	ASSERT_EQ_INT(3, ftx_queue_count());
	ASSERT_EQ_STR("CQ", ftx_queue_callsign_at(2));

	/* SWITCH click policy suspends AA1AA to front (rank 0) */
	field_set("FTX_CLICK_BEHAVIOR", "SWITCH");
	mock_ft8_line_t l5;
	make_ft8_line(&l5, "120000", "-03", "1300", "CQ", "EE5EE", "EL29", STYLE_GRID);
	ftx_call_or_continue(l5.line, l5.len, l5.spans, true);
	ASSERT_EQ_STR("EE5EE", field_str("CALL"));
	ASSERT_EQ_STR("AA1AA", ftx_queue_callsign_at(0));

	/* Clearing queue empties cleanly; CQ when idle transmits immediately */
	ftx_queue_clear();
	ft8_abort(true);
	call_wipe();
	ASSERT_EQ_INT(0, ftx_queue_count());
	ftx_request_cq("CQ POTA K7TEST DN70");
	ASSERT_EQ_INT(0, ftx_queue_count());
	ASSERT_EQ_STR("CQ POTA K7TEST DN70", ftx_tx_text_for_test());

	return 0;
}

static int test_cqresp_verdicts(void)
{
	reset_ftx_test_env();

	/* FTX_AUTO != CQRESP -> IDLE */
	field_set("FTX_AUTO", "ANS");
	ASSERT_EQ_INT(FTX_CQRESP_IDLE, ftx_cqresp_decide(10));

	/* FTX_AUTO == CQRESP, idle, candidate present -> ANSWER_CANDIDATE */
	field_set("FTX_AUTO", "CQRESP");
	ASSERT_EQ_INT(FTX_CQRESP_ANSWER_CANDIDATE, ftx_cqresp_decide(10));
	ASSERT_EQ_INT(FTX_CQRESP_IDLE, ftx_cqresp_decide(-1));

	/* Active outbound TX -> BUSY */
	ftx_request_cq("CQ K7TEST DN70");
	ASSERT_EQ_INT(FTX_CQRESP_BUSY, ftx_cqresp_decide(10));

	/* Outbound aborted, queue non-empty -> RESUME_QUEUE (drains queue before chasing new CQs) */
	ft8_abort(true);
	field_set("CALL", "W1AW"); /* make queue accept an item */
	ftx_request_cq("CQ K7TEST DN70");
	call_wipe();
	ASSERT_EQ_INT(1, ftx_queue_count());
	ASSERT_EQ_INT(FTX_CQRESP_RESUME_QUEUE, ftx_cqresp_decide(10));

	return 0;
}

int main(void)
{
	RUN_TEST(test_slot_timing_guards);
	RUN_TEST(test_enqueue_preserves_active_qso_and_slot_parity);
	RUN_TEST(test_full_qso_sequence_adif_log_and_dequeue);
	RUN_TEST(test_queue_policies_switch_and_queueable_cq);
	RUN_TEST(test_cqresp_verdicts);

	TEST_SUMMARY("test_ftx_queue");
}
