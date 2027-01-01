#ifndef _CONDOR_DOCKER_PROC_H
#define _CONDOR_DOCKER_PROC_H

#include "vanilla_proc.h"

#include "starter.h"
extern Starter *starter;

class DockerProc : public VanillaProc {
	public:
		DockerProc( ClassAd * jobAd );
		virtual ~DockerProc();

		virtual int StartJob();
		virtual int LaunchContainer();
		virtual int PullImage();
		virtual ReapResult JobReaper( int pid, int status );
		virtual int ExecReaper( int pid, int status );
		virtual int PullReaper( int pid, int status );
		virtual bool JobExit();

		virtual void Suspend();
		virtual void Continue();

		virtual bool Remove();
		virtual bool Hold();

		// For when Docker's CRiU actually does something useful.
		// You'll also need to turn periodic checkpoints on in the rest of
		// the code; see V8_1-gittrac_4297-branch or V8_1-vc-branch.
		// virtual bool Ckpt();
		// virtual void CpktDone();

		virtual bool ShutdownGraceful();
		virtual bool ShutdownFast();

		virtual bool PublishUpdateAd( ClassAd * jobAd );
		virtual void PublishToEnv( Env * env );

		virtual void SetupDockerSsh();
		virtual int  AcceptSSHClient(Stream *stream);

		virtual void getStats( int timerID = -1 );
		static bool Detect();
		static bool Version( std::string & version );

		std::string DockerErrorFile() {
			return std::string(starter->GetWorkingDir(WD::OUTER)) + "/.docker_stderror";
		}
	protected:
		virtual bool restartCheckpointedJob();
	private:
		void refuseLaunch(const char *reason);
		void removeCredentials();
		void recordOOMKill();
		bool initReportsOOMKill() const;

		// Removes the registry credentials at the end of a scope, unless
		// docker has been started and still needs them.
		class CredentialsGuard {
			public:
				explicit CredentialsGuard(DockerProc &proc) : m_proc(proc) {}
				~CredentialsGuard() { if (!m_in_use) { m_proc.removeCredentials(); } }
				CredentialsGuard(const CredentialsGuard &) = delete;
				CredentialsGuard &operator=(const CredentialsGuard &) = delete;

				// Takes and returns the result of starting docker.
				int keepIf(int started) { m_in_use = (started == TRUE); return started; }
			private:
				DockerProc &m_proc;
				bool m_in_use{false};
		};

		ReliSock listener;
		std::string containerID;
		std::string containerName;
		std::string imageName;
		// The "sha256:..." content hash of the image we actually ran,
		// as reported by docker.  Sent to the shadow in the update ad.
		std::string imageHash;
		int updateTid;
		uint64_t memUsage, max_memUsage, netIn, netOut, userCpu, sysCpu;
		bool waitForCreate;
		bool launchRefused; // the configuration refused to create a container
		bool oomKilled{false}; // the OOM killer has killed a process of this job
		std::string oomReportFile; // where our init process in the container writes, if we use it
		bool madeCredentialsDir{false}; // and have not removed it yet
		int execReaperId;

		bool shouldAskForServicePorts;
		ClassAd serviceAd;
};

#endif /* _CONDOR_DOCKER_PROC_H */
