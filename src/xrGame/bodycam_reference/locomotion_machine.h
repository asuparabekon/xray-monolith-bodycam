#pragma once
#include "montage_blend.h"
#include "gait_blend.h"
#include <variant>
#include <array>
#include <optional>
#include <utility>
#include <vector>

namespace BodycamReference
{
float LocomotionTransitionDuration(double duration, double destinationWeight);
using LocomotionBlend = std::variant<MontageBlend, CubicRangeBlend>;
struct LocomotionTransitionChoice
{
	unsigned next;
	double duration;
	bool inertial = false;
	bool customCurve = false; // The machine's custom blend curve instead of its default.
};
struct LocomotionTransitionRecord
{
	unsigned id, previous, next;
	float duration;
	float elapsed = 0;
	float alpha = 0;
	bool active = true;
	LocomotionBlend blend;
};
struct LocomotionStateUpdate
{
	unsigned state;
	float weight;
	bool activeBranch = false;
};
struct LocomotionTransitionStart
{
	unsigned id, previous, next;
	float duration;
};
struct LocomotionMachineTrace
{
	std::vector<float> publishedBefore, currentWeights;
	std::vector<LocomotionTransitionStart> started;
	std::vector<unsigned> initializedStates, skippedFirstRecords, completed, removed;
	std::vector<LocomotionStateUpdate> updates, contextUpdates;
	unsigned currentState;
	bool cyclesUpdated = false;
};
// The animation proxy's double-buffered machine weights: updates write the current bank, readers see
// the bank published last. Both banks start zero; Initialize zeroes them and keeps the bank index.
class MachineWeightPublication
{
public:
	explicit MachineWeightPublication(unsigned count) { Initialize(count); }
	MachineWeightPublication(unsigned count, std::vector<float> published) : banks_{ std::vector<float>(count), std::move(published) } {}
	void Initialize(unsigned count);
	// Clears the current bank; Prepare also marks it for publication.
	void Clear();
	void Prepare();
	void Write(unsigned index, double weight);
	float Read(unsigned index) const;
	const std::vector<float>& Current() const { return banks_[current_]; }
	const std::vector<float>& Published() const { return banks_[1 - current_]; }
	unsigned Bank() const { return current_; }
	// Publish flips only after a Prepare; Flip always does.
	bool Publish();
	void Flip();

private:
	std::array<std::vector<float>, 2> banks_;
	unsigned current_ = 0;
	bool pending_ = false;
};
// State machine with transition records and double-buffered weight publication. The default
// transition rules are the three-state Idle/Moving/Stop machine.
class LocomotionMachine
{
public:
	explicit LocomotionMachine(unsigned currentState = 0, std::vector<float> publishedWeights = { 0, 0, 0 }, bool firstUpdate = true);
	virtual ~LocomotionMachine() = default;
	virtual void Reinitialize(unsigned initialState = 0);
	unsigned PublicationBank() const { return banks_.Bank(); }
	void PrepareProxyUpdate();
	void PublishProxyUpdate();
	float PublicWeight(unsigned state) const;
	float InternalWeight(unsigned state) const;
	LocomotionMachineTrace Update(double dt, bool shouldMove, double parentWeight = 1, bool activeBranch = true);
	void RecordDiagnostics(bool enabled) { recordDiagnostics_ = enabled; }
	bool RecordsDiagnostics() const { return recordDiagnostics_; }
	bool Publish();
	unsigned CurrentState() const { return currentState_; }
	const std::vector<LocomotionTransitionRecord>& Records() const { return records_; }

protected:
	LocomotionMachine(unsigned count, unsigned currentState, std::vector<float> publishedWeights, bool firstUpdate, unsigned limit);
	virtual std::optional<LocomotionTransitionChoice> SelectTransition(bool shouldMove);
	virtual float Duration(const LocomotionTransitionChoice& choice, float destinationWeight) const;
	virtual LocomotionBlend NewBlend(const LocomotionTransitionChoice& choice, float duration) const;
	virtual float StackAlpha(const LocomotionTransitionRecord& record) const;
	virtual void AfterStateChange(unsigned, unsigned, bool, float) {}
	unsigned stateCount_, currentState_, transitionLimit_;
	bool firstUpdate_;

private:
	MachineWeightPublication banks_;
	unsigned nextRecordId_ = 0;
	bool recordDiagnostics_ = true;
	std::vector<LocomotionTransitionRecord> records_;
};
}
