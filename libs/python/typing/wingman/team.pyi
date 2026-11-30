from __future__ import annotations

from typing import Any, Callable

def join_team(team_id: str, member_id: str | None = ...) -> bool:
	"""Join a team; memberId is auto-generated when omitted (camelCase form: joinTeam)."""
def leave_team() -> bool:
	"""Leave the team (camelCase form: leaveTeam)."""
def create_vote(subject: str, timeout: float | None = ...) -> bool:
	"""Create a vote (camelCase form: createVote)."""
def cast_vote(vote_id: str, response: str) -> bool:
	"""Cast a vote (camelCase form: castVote)."""
def get_vote_result(vote_id: str) -> str:
	"""Query the vote result (camelCase form: getVoteResult)."""
def report_status(status: dict[str, Any] | str) -> bool:
	"""Report this machine's status (camelCase form: reportStatus)."""
def broadcast(message: dict[str, Any] | str) -> bool:
	"""Broadcast a message to the whole team (camelCase form: broadcast)."""
def get_team_status() -> str:
	"""Team status (camelCase form: getTeamStatus)."""
def is_joined() -> bool:
	"""Whether this machine has joined a team (camelCase form: isJoined)."""
def get_member_id() -> str:
	"""This machine's member ID (camelCase form: getMemberId)."""
def on(event: str, callback: Callable[[str], Any]) -> bool:
	"""Subscribe to team events (join/leave/message/vote, etc.; event names carry the team. prefix);
	the callback's argument is the event payload as a JSON string."""
