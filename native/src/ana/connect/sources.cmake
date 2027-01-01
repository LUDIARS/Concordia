# W08 / W09 つなぎ: Actio の条件の読み取り・Genius の参考意見・エージェントへの依頼 (Nexus の台帳と観測)
list(APPEND CONCORDIA_ANA_SOURCES
	connect/task_conditions.cpp
	connect/actio_basis.cpp
	connect/genius_advice.cpp
	connect/agent_runs.cpp
	connect/job_runs.cpp
	connect/agent_tasks.cpp
	connect/skill_chain.cpp
	connect/money_message.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	connect_actio
	connect_genius
	connect_agent_runs
	connect_job_runs
	connect_agent_tasks
	connect_skills
)
