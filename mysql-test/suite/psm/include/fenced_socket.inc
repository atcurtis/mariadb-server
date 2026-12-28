# The tests of psm_fence_socket: fmp_a and fmp_b, which each test starts
--source suite/psm/include/have_proc.inc
--source suite/psm/include/have_psm_fence.inc
--source suite/psm/include/fence_same_user.inc
--source suite/psm/include/have_deep_thought.inc
--replace_regex /\.dll/.so/
eval INSTALL PLUGIN Deep_Session SONAME '$PSM_EXAMPLE_SO';
--disable_query_log
call mtr.add_suppression("fmp on .*fmp_[ab].sock");
--enable_query_log
SET @pool= @@psm_fence_pool_size;
SET @kill_timeout= @@psm_fence_kill_timeout;
CREATE FUNCTION test.thought() RETURNS INT NO SQL
  LANGUAGE Deep_Thought FENCED EXTERNAL NAME 'pid';
CREATE FUNCTION test.sess() RETURNS INT NO SQL
  LANGUAGE Deep_Session FENCED EXTERNAL NAME 'pid';
