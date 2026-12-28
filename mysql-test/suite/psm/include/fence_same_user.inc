# The test kills fence processes, looks at the files they make, or starts
# leaders of its own: not for a run through the leader of another user, see
# fenced_other_user.test
if ($PSM_FENCE_USER_SOCKET)
{
  --skip Needs fence processes of the user who runs the tests
}
