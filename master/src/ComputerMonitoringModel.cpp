// SPDX-FileCopyrightText: 2018-2026 Tobias Junghans <tobydox@veyon.io>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "BoardRegistry.h"
#include "ComputerControlListModel.h"
#include "ComputerMonitoringModel.h"

#if defined(QT_TESTLIB_LIB)
#include <QAbstractItemModelTester>
#endif


ComputerMonitoringModel::ComputerMonitoringModel(QObject* parent) :
	QSortFilterProxyModel(parent)
{
#if defined(QT_TESTLIB_LIB)
	new QAbstractItemModelTester(this, QAbstractItemModelTester::FailureReportingMode::Warning, this);
#endif

	setFilterCaseSensitivity(Qt::CaseInsensitive);
	setUserLoginNameRole(ComputerControlListModel::UserLoginNameRole);
}



void ComputerMonitoringModel::setStateRole(int role)
{
	beginResetModel();
	m_stateRole = role;
	endResetModel();
}



void ComputerMonitoringModel::setUserLoginNameRole(int role)
{
	beginResetModel();
	m_userLoginNameRole = role;
	endResetModel();
}



void ComputerMonitoringModel::setStateFilter(ComputerControlInterface::State state)
{
	beginResetModel();
	m_stateFilter = state;
	endResetModel();
}



void ComputerMonitoringModel::setFilterNonEmptyUserLoginNames(bool enabled)
{
	if (enabled != m_filterNonEmptyUserLoginNames)
	{
		beginResetModel();
		m_filterNonEmptyUserLoginNames = enabled;
		endResetModel();
	}
}



void ComputerMonitoringModel::setFilterNotConnected(bool enabled)
{
	if (enabled != m_filterNotConnected)
	{
		beginResetModel();
		m_filterNotConnected = enabled;
		endResetModel();
	}
}



bool ComputerMonitoringModel::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const
{
	if (m_stateFilter != ComputerControlInterface::State::None &&
		m_stateRole >= 0 &&
		sourceModel()->data(sourceModel()->index(sourceRow, 0, sourceParent),
							m_stateRole)
				.value<ComputerControlInterface::State>() != m_stateFilter)
	{
		return false;
	}

	if (m_filterNonEmptyUserLoginNames &&
		userLoginNameRole() >= 0 &&
		sourceModel()->data(sourceModel()->index(sourceRow, 0, sourceParent),
							m_userLoginNameRole)
			.toString()
			.isEmpty())
	{
		return false;
	}

	const auto index = sourceModel()->index(sourceRow, 0, sourceParent);

	// интерактивная доска, заведённая в Configurator как ПК, - не компьютер с Veyon: её показывают «Трансляция» и карта
	if (const auto board = sourceModel()->data(index, ComputerControlListModel::ControlInterfaceRole).value<ComputerControlInterface::Pointer>();
		board && BoardRegistry::instance().isBoard(board->computer()))
	{
		return false;
	}

	if (m_filterNotConnected &&
		m_stateRole >= 0 &&
		sourceModel()->data(index, m_stateRole).value<ComputerControlInterface::State>() == ComputerControlInterface::State::Connected)
	{
		return false;
	}

	if (QSortFilterProxyModel::filterAcceptsRow(sourceRow, sourceParent))
	{
		return true;
	}

	// подпись зависит от настроек, а искать нужно и по ПК, и по пользователю
	const auto controlInterface = sourceModel()->data(index, ComputerControlListModel::ControlInterfaceRole)
									  .value<ComputerControlInterface::Pointer>();
	return controlInterface &&
		(controlInterface->computerName().contains(filterRegularExpression()) ||
		 controlInterface->userLoginName().contains(filterRegularExpression()) ||
		 controlInterface->userFullName().contains(filterRegularExpression()));
}
