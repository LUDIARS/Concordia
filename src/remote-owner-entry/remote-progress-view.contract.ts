export default {
  post(
    result: {
      proposal: { id: string; state: string };
      session: { session_id: string; status: string; progress_status: { kind: string } } | null;
    },
    proposal: { id: string; state: string },
    session: { id: string; status: string } | null | undefined,
  ): boolean {
    if (!result || !result.proposal) return false;
    if (result.proposal.id !== proposal.id || result.proposal.state !== proposal.state) return false;
    if (!session) return result.session === null;
    return (
      result.session !== null
      && result.session.session_id === session.id
      && result.session.status === session.status
      && result.session.progress_status?.kind === "progress_status"
    );
  },
};
